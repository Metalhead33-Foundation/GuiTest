#include "EmitInternal.hpp"
#include "EmitShared.hpp"
#include "frontend/wit/WitFrontend.hpp"

#include <cstddef>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace WASM::Bindings::detail {

using Json = nlohmann::ordered_json;

// Forward declarations: the typed forms sit next to the JSON ones, and the JSON
// ones call them.
std::string cppTypedefName(const Entry &entry);
std::string cppCallableName(const Entry &entry);
std::string cppReturnType(const Entry &entry);
void emitCppParams(std::ostringstream &out, const Entry &entry);
void emitCppParam(std::ostringstream& out, const Entry& entry, std::size_t i,
		const ValueType& param);
void emitCppPointerTypedef(std::ostringstream &out, const Entry &entry,
		const std::string &typedefName);
void emitCppImportDeclaration(std::ostringstream &out, const Entry &entry);
void emitCppExportDeclaration(std::ostringstream &out, const Entry &entry);
void emitCppImportStub(std::ostringstream &out, const Entry &entry);

std::string cppTypedefName(const Json &entry) {
	return cppTypedefName(Entry::fromJson(entry, false));
}

std::string cppTypedefName(const Entry &entry) {
	return "wasmjit_" + sanitize(entry.name) + "_fn";
}

std::string cppCallableName(const Json &entry) {
	return cppCallableName(Entry::fromJson(entry, false));
}

std::string cppCallableName(const Entry &entry) {
	return "wasmjit_" + sanitize(entry.name);
}

std::string cppReturnType(const Json &entry) {
	return cppReturnType(Entry::fromJson(entry, false));
}

std::string cppReturnType(const Entry &entry) {
	const std::vector<ValueType> &results = entry.function.results;
	return results.size() == 1 ? cType(results[0]) : "void";
}

void emitCppParam(std::ostringstream& out, const Json& entry, std::size_t i,
		const Json& param)
{
	emitCppParam(out, Entry::fromJson(entry, false), i,
			ValueType::fromJson(param));
}

//! Emits one C parameter, expanding a vector into the canonical two scalar words.
//! @param out Stream to write to.
//! @param entry The function entry the parameter belongs to.
//! @param i Parameter index.
//! @param param Storage type of the parameter.
void emitCppParam(std::ostringstream& out, const Entry& entry, std::size_t i,
		const ValueType& param)
{
if (cType(param) == "wasm_v128") {
// Native side: two scalar words, low first (decision note section 28). An
// aggregate would be passed by reference on MS x64.
out << "uint64_t " << argumentName(entry, i) << "_lo, uint64_t "
<< argumentName(entry, i) << "_hi";
} else {
out << cType(param) << " " << argumentName(entry, i);
}
}

void emitCppParams(std::ostringstream &out, const Json &entry) {
	emitCppParams(out, Entry::fromJson(entry, false));
}

void emitCppParams(std::ostringstream &out, const Entry &entry) {
	const std::vector<ValueType> &params = entry.function.params;
	out << "WASM::VMContext* context";
	for (std::size_t i = 0; i < params.size(); ++i) {
		out << ", ";
		emitCppParam(out, entry, i, params[i]);
	}
	if (entry.function.results.size() > 1u)
		out << ", void* result";
}

void emitCppPointerTypedef(std::ostringstream &out, const Json &entry,
			   const std::string &typedefName) {
	emitCppPointerTypedef(out, Entry::fromJson(entry, false), typedefName);
}

void emitCppPointerTypedef(std::ostringstream &out, const Entry &entry,
			   const std::string &typedefName) {
	out << "using " << typedefName << " = " << cppReturnType(entry) << " (*)(";
	emitCppParams(out, entry);
	out << ");";
	if (entry.function.results.size() == 1 && isReference(entry.function.results[0]))
		out << " // result ownership: explicit";
	out << "\n";
}

void emitCppImportDeclaration(std::ostringstream &out, const Json &entry) {
	emitCppImportDeclaration(out, Entry::fromJson(entry, true));
}

void emitCppImportDeclaration(std::ostringstream &out, const Entry &entry) {
	// A G2H import is a function the host implements; no function-pointer
	// typedef is needed for the declaration.
	out << cppReturnType(entry) << " " << importName(entry) << "(";
	emitCppParams(out, entry);
	out << ");\n";
}

void emitCppExportDeclaration(std::ostringstream &out, const Json &entry) {
	emitCppExportDeclaration(out, Entry::fromJson(entry, false));
}

void emitCppExportDeclaration(std::ostringstream &out, const Entry &entry) {
	emitCppPointerTypedef(out, entry, cppTypedefName(entry));
	out << "extern " << cppTypedefName(entry) << " " << cppCallableName(entry) << ";\n";
}

void emitCppImportStub(std::ostringstream &out, const Json &entry) {
	emitCppImportStub(out, Entry::fromJson(entry, true));
}

void emitCppImportStub(std::ostringstream &out, const Entry &entry) {
	const std::vector<ValueType> &results = entry.function.results;
	const std::string name = importName(entry);
	out << "// host import: " << importComment(entry) << "\n";
	out << cppReturnType(entry) << " " << name << "(";
	emitCppParams(out, entry);
	out << ")\n{\n";
	out << "\t(void)context;\n";
	for (std::size_t i = 0; i < entry.function.params.size(); ++i)
		out << "\t(void)" << argumentName(entry, i) << ";\n";
	if (results.size() > 1u)
		out << "\t(void)result;\n";
	out << "\t// TODO: implement this host import.\n";
	if (results.size() == 1 && isReference(results[0]))
		out << "\treturn nullptr;\n";
	else if (results.size() == 1)
		out << "\treturn {};\n";
	out << "}\n\n";
}


std::string witCppDefinitionName(const Json& document, std::size_t index)
{
	return witOpaqueTypeName(witTypeDisplayName(document, index));
}

std::string witCppType(const Json& document, const Json& type)
{
	return cType(witResolveType(document, type));
}

bool witCppIsVoid(const Json& document, const Json& type)
{
	if (type.is_null())
		return true;
	const Json resolved = witResolveType(document, type);
	return resolved.value("type", "") == "void";
}

std::string witCppIdent(std::string_view raw)
{
	std::string name = sanitize(raw);
	static const std::set<std::string_view> kKeywords = {
		"alignas", "alignof", "and", "and_eq", "asm", "auto", "bitand", "bitor",
		"bool", "break", "case", "catch", "char", "char8_t", "char16_t", "char32_t",
		"class", "compl", "concept", "const", "consteval", "constexpr", "constinit",
		"const_cast", "continue", "co_await", "co_return", "co_yield", "decltype",
		"default", "delete", "do", "double", "dynamic_cast", "else", "enum",
		"explicit", "export", "extern", "false", "final", "float", "for", "friend",
		"goto", "if", "import", "inline", "int", "long", "module", "mutable",
		"namespace", "new", "noexcept", "not", "not_eq", "nullptr", "operator",
		"or", "or_eq", "override", "private", "protected", "public", "register",
		"reinterpret_cast", "requires", "return", "short", "signed", "sizeof",
		"static", "static_assert", "static_cast", "struct", "switch", "template",
		"this", "thread_local", "throw", "true", "try", "typedef", "typeid",
		"typename", "union", "unsigned", "using", "virtual", "void", "volatile",
		"wchar_t", "while", "xor", "xor_eq"
	};
	if (kKeywords.count(name) != 0u)
		name.push_back('_');
	return name;
}

void emitWitCppNamedField(std::ostringstream& out, const Json& document,
		const Json& field)
{
	if (!field.is_object() || !field.contains("name")
			|| !field.at("name").is_string())
		return;
	out << "\t" << witCppType(document, field.value("type", Json{})) << " "
		<< witCppIdent(field.at("name").get<std::string>()) << ";\n";
}

void emitWitCppRecord(std::ostringstream& out, const Json& document,
		const Json& kind)
{
	const auto fields = kind.at("record").find("fields");
	if (fields == kind.at("record").end() || !fields->is_array())
		return;
	for (const Json& field : *fields)
		emitWitCppNamedField(out, document, field);
}

void emitWitCppVariant(std::ostringstream& out, const Json& document,
		const Json& kind)
{
	const Json& variant = kind.at("variant");
	const auto cases = variant.find("cases");
	if (cases == variant.end() || !cases->is_array())
		return;
	out << "\tenum class Tag : std::uint32_t {\n";
	std::size_t caseIndex = 0;
	for (const Json& alternative : *cases) {
		out << "\t\t" << witCppIdent(alternative.value("name", std::string()))
			<< " = " << caseIndex++ << ",\n";
	}
	out << "\t};\n\tTag tag;\n";
	bool hasPayload = false;
	for (const Json& alternative : *cases)
		if (alternative.contains("type") && !alternative.at("type").is_null())
			hasPayload = true;
	if (!hasPayload)
		return;
	out << "\tunion {\n";
	for (const Json& alternative : *cases) {
		if (!alternative.contains("type") || alternative.at("type").is_null())
			continue;
		out << "\t\t" << witCppType(document, alternative.at("type")) << " "
			<< witCppIdent(alternative.value("name", std::string())) << ";\n";
	}
	out << "\t} payload;\n";
}

void emitWitCppTuple(std::ostringstream& out, const Json& document,
		const Json& kind)
{
	const auto types = kind.at("tuple").find("types");
	if (types == kind.at("tuple").end() || !types->is_array())
		return;
	std::size_t fieldIndex = 0;
	for (const Json& field : *types)
		out << "\t" << witCppType(document, field) << " field_" << fieldIndex++
			<< ";\n";
}

void emitWitCppFlags(std::ostringstream& out, const Json& kind,
		const std::string& name)
{
	const Json& flags = kind.at("flags");
	const auto values = flags.find("flags");
	if (values == flags.end() || !values->is_array())
		return;
	const bool wide = values->size() > 32u;
	std::size_t bit = 0;
	for (const Json& flag : *values) {
		out << "constexpr " << name << " "
			<< sanitize(name + "_" + flag.value("name", std::string())) << " = "
			<< "(" << name << ")(" << (wide ? "1ULL" : "1u") << " << " << bit++ << ");\n";
	}
}

void emitWitCppTypeDefinitions(std::ostringstream& out, const Json& schema)
{
	if (schema.value("frontend", "") != "wit"
			|| !schema.contains("types") || !schema.at("types").is_array())
		return;
	const Json document = { { "types", schema.at("types") } };
	std::set<std::string> emitted;
	std::size_t index = 0;
	for (const Json& definition : schema.at("types")) {
		++index;
		if (!definition.is_object() || witTypeIsAlias(definition)
				|| !definition.contains("kind"))
			continue;
		const Json& kind = definition.at("kind");
		const std::string name = witCppDefinitionName(document, index - 1);
		if (!emitted.insert(name).second)
			continue;
		if (kind.is_string()) {
			if (kind.get<std::string>() == "resource") {
				out << "// WIT resource handle; ownership is tracked by the\n"
					   "// backend resource table.\n"
					<< "struct " << name << " {\n\tuint32_t handle;\n};\n";
			}
			continue;
		}
		if (!kind.is_object())
			continue;
		if (kind.contains("enum")) {
			const auto cases = kind.at("enum").find("cases");
			out << "enum class " << name << " : std::uint32_t {\n";
			if (cases != kind.at("enum").end() && cases->is_array()) {
				std::size_t value = 0;
				for (const Json& entry : *cases) {
					const std::string caseName = entry.is_string()
							? entry.get<std::string>()
							: entry.value("name", std::string());
					out << "\t" << witCppIdent(caseName) << " = " << value++
						<< ",\n";
				}
			}
			out << "};\n";
		} else if (kind.contains("flags")) {
			emitWitCppFlags(out, kind, name);
		} else if (kind.contains("record") || kind.contains("variant")
				|| kind.contains("tuple") || kind.contains("list")
				|| kind.contains("option") || kind.contains("result")
				|| kind.contains("handle") || kind.contains("stream")
				|| kind.contains("future")) {
			if (kind.contains("handle")) {
				const Json& handle = kind.at("handle");
				out << (handle.contains("own")
						? "// owned WIT handle; release through the backend resource table.\n"
						: "// borrowed WIT handle; valid for the enclosing call scope.\n");
			}
			out << "struct " << name << " {\n";
			if (kind.contains("record"))
				emitWitCppRecord(out, document, kind);
			else if (kind.contains("variant"))
				emitWitCppVariant(out, document, kind);
			else if (kind.contains("tuple"))
				emitWitCppTuple(out, document, kind);
			else if (kind.contains("list")) {
				out << "\tuint32_t length;\n\t"
					<< witCppType(document, kind.at("list")) << "* data;\n";
			} else if (kind.contains("option")) {
				out << "\tuint8_t is_some;\n";
				if (!witCppIsVoid(document, kind.at("option")))
					out << "\t" << witCppType(document, kind.at("option"))
						<< " value;\n";
			} else if (kind.contains("result")) {
				out << "\tuint8_t is_err;\n";
				if (!witCppIsVoid(document, kind.at("result").value("ok", Json{})))
					out << "\t" << witCppType(document,
							kind.at("result").value("ok", Json{})) << " ok;\n";
				if (!witCppIsVoid(document, kind.at("result").value("err", Json{})))
					out << "\t" << witCppType(document,
							kind.at("result").value("err", Json{})) << " err;\n";
			} else if (kind.contains("handle"))
				out << "\tuint32_t handle;\n";
			else if (kind.contains("stream") || kind.contains("future"))
				out << "// stream/future endpoint; drop both ends through the backend.\n"
					<< "\tuint32_t handle;\n";
			out << "};\n";
		}
	}
}

std::string emitCppTypedefsImpl(const Json& schema, const Schema& typed)
{
	if (typed.direction == Direction::GuestToGuest)
		return "// cpp-typedefs is not applicable to G2G; project the producer "
			   "schema to g2h or h2g first.\n";

	std::set<std::string> refs;
	collectSchemaRefs(schema, refs);
	const bool emitImports = typed.direction != Direction::HostToGuest;
	const bool emitExports = typed.direction != Direction::GuestToHost;
	std::ostringstream out;
	out << "// Generated C++ binding surface from the " << typed.id << " "
		<< directionName(typed.direction) << " schema. Do not edit.\n";
	out << "#ifndef WASMJIT_GENERATED_" << sanitize(typed.module)
		<< "_CALLABLES_HPP\n#define WASMJIT_GENERATED_" << sanitize(typed.module)
		<< "_CALLABLES_HPP\n\n";
	out << "#include <cstdint>\n\n";
	out << "namespace WASM { struct VMContext; struct ModuleInstance; class RegistryImportResolver; }\n";
	// A v128 crosses the C boundary as two scalar words, low first (decision
	// note §28); a parameter is emitted as two uint64_t, never as this struct,
	// because MS x64 passes 16-byte aggregates by reference.
	out << "struct wasm_v128 { std::uint64_t lo; std::uint64_t hi; };\n";
	emitWitOpaqueTypes(out, schema, true);
	emitWitCppTypeDefinitions(out, schema);
	for (const std::string& ref : refs) {
		if (ref.rfind("wasmjit_wit_", 0) == 0)
			continue;
		out << "struct " << ref << ";\n";
	}
	out << "\n// A Callable's fnPtr is `ret f(VMContext*, params...)`; multi-value\n"
		   "// results use a trailing result buffer.\n";
	if (emitImports) {
		out << "\nextern \"C\" {\n";
		out << "\n// Host imports the guest expects you to implement (G2H).\n";
		forEachFunction(typed, true, [&](const Entry& entry) {
			emitCppImportDeclaration(out, entry);
		});
		out << "\n} // extern \"C\"\n";
		out << "\n// C++-only: publish the implementations above into a synthetic\n"
			   "// Wasm import module. This declaration is deliberately outside\n"
			   "// the C ABI block.\n";
		out << "bool wasmjit_" << sanitize(typed.module)
			<< "_register_imports(WASM::RegistryImportResolver& registrar);\n";
	}
	if (emitExports) {
		out << "\n// Guest exports the host can resolve (H2G).\n";
		forEachFunction(typed, false, [&](const Entry& entry) {
			out << "// export: " << exportComment(entry) << "\n";
			emitCppExportDeclaration(out, entry);
		});
		out << "\n// C++-only: resolve the pointers above from a loaded module instance.\n";
		out << "bool wasmjit_" << sanitize(typed.module)
			<< "_load_callables(WASM::ModuleInstance* instance);\n";
	}
	out << nonFunctionNotes(schema);
	out << "\n#endif // WASMJIT_GENERATED_" << sanitize(typed.module)
		<< "_CALLABLES_HPP\n";
	return out.str();
}


std::string emitCppSourceImpl(const Json& schema, const Schema& typed)
{
	if (typed.direction == Direction::GuestToGuest)
		return "// cpp-source is not applicable to G2G; project the producer "
			   "schema to g2h or h2g first.\n";

	const bool emitImports = typed.direction != Direction::HostToGuest;
	const bool emitExports = typed.direction != Direction::GuestToHost;
	const std::string module = sanitize(typed.module);
	std::ostringstream out;
	out << "// Generated C++ binding implementation from the " << typed.id << " "
		<< directionName(typed.direction) << " schema. Do not edit.\n";
	out << "#include \"wasmjit_" << module << "_callables.hpp\"\n";
	if (emitImports)
		out << "#include <WasmBase/WasmRegistryImportResolver.hpp>\n"
			   "#include <WasmBase/WasmNativeImport.hpp>\n";
	if (emitExports)
		out << "#include <WasmBase/WasmModuleInstance.hpp>\n"
			   "#include <array>\n"
			   "#include <optional>\n"
			   "#include <string_view>\n"
			   "#include <type_traits>\n";
	out << "\n";
	if (emitImports) {
		forEachFunction(typed, true, [&](const Entry& entry) {
			emitCppImportStub(out, entry);
		});
		out << "// Publish the host implementations as a synthetic Wasm import module.\n";
		out << "// This is C++, not part of the C ABI surface; the concrete module\n";
		out << "// registry avoids one virtual module lookup per function.\n";
		out << "bool wasmjit_" << module
			<< "_register_imports(WASM::RegistryImportResolver& registrar)\n{\n";
		std::map<std::string, std::vector<const Entry*>> importsByModule;
		forEachFunction(typed, true, [&](const Entry& entry) {
			importsByModule[importModule(entry)].push_back(&entry);
		});
		for (const auto& [importModuleName, entries] : importsByModule) {
			out << "\t{\n\t\tauto& module = registrar.moduleRegistry("
				<< quoteName(importModuleName, false) << ");\n";
			out << "\t\tmodule.registerFunctions({\n";
			for (const Entry* entry : entries) {
				out << "\t\t\t{ " << quoteName(entry->name, false)
					<< ",\n\t\t\t  WASM::nativeImport<&" << importName(*entry)
					<< ">() },\n";
			}
			out << "\t\t});\n\t}\n";
		}
		out << "\treturn true;\n}\n\n";
	}
	if (emitExports) {
		out << "// Definitions of the resolveable guest export pointers.\n";
		forEachFunction(typed, false, [&](const Entry& entry) {
			out << cppTypedefName(entry) << " " << cppCallableName(entry)
				<< " = nullptr;\n";
		});
		out << "\n// Resolve every guest export from a module instance.\n";
		out << "// C++ forbids static_cast from void* to a function pointer; the\n"
			   "// Callable ABI boundary uses reinterpret_cast.\n";
		out << "bool wasmjit_" << module
			<< "_load_callables(WASM::ModuleInstance* instance)\n{\n";
		out << "\tif (instance == nullptr)\n\t\treturn false;\n";
		out << "\tbool ok = true;\n";
		std::size_t exportCount = 0;
		forEachFunction(typed, false, [&](const Entry&) { ++exportCount; });
		if (exportCount == 0) {
			out << "\treturn ok;\n}\n";
		} else {
			out << "\tstatic constexpr std::array<std::string_view, " << exportCount
				<< "> names = {\n";
			forEachFunction(typed, false, [&](const Entry& entry) {
				out << "\t\t" << quoteName(entry.name, false) << ",\n";
			});
			out << "\t};\n";
			out << "\tstd::array<std::optional<WASM::Callable>, " << exportCount
				<< "> callables{};\n";
			out << "\tinstance->exportedFunctions(names, callables);\n";
			out << "\tconst auto assignCallable = [&](const std::optional<WASM::Callable>& callable,\n"
				   "\t\t\t\t\t\t\t\t auto& target) {\n";
			out << "\t\tusing Target = std::decay_t<decltype(target)>;\n";
			out << "\t\tif (!callable) {\n";
			out << "\t\t\ttarget = nullptr;\n";
			out << "\t\t\tok = false;\n";
			out << "\t\t\treturn;\n";
			out << "\t\t}\n";
			out << "\t\ttarget = reinterpret_cast<Target>(callable->fnPtr);\n";
			out << "\t};\n";
			std::size_t index = 0;
			forEachFunction(typed, false, [&](const Entry& entry) {
				out << "\tassignCallable(callables[" << index++ << "], "
					<< cppCallableName(entry) << ");\n";
			});
			out << "\treturn ok;\n}\n";
		}
	}
	out << nonFunctionNotes(schema);
	return out.str();
}


std::string emitCppAdapterImpl(const Json& schema, const Schema& typed)
{
	if (typed.direction != Direction::HostToGuest)
		return "// cpp-adapter is an H2G (host calls guest) surface; no output "
			   "for " + std::string(directionName(typed.direction)) + ".\n";
	if (typed.extras.value("kind", "module") == "component")
		return "// Component adapters are not generated yet; use the C header and "
			   "ComponentFunction.\n";

	std::set<std::string> refs;
	collectSchemaRefs(schema, refs);

	std::ostringstream out;
	out << "// Generated adapter from the " << typed.id << " "
		<< directionName(typed.direction) << " schema. Do not edit.\n";
	out << "#include <WasmBase/WasmRuntime.hpp>\n";
	out << "#include <cstdint>\n";
	out << "#include <stdexcept>\n";
	out << "#include <string>\n\n";
	// A v128 crosses the C boundary as two scalar words, low first (decision
	// note §28); a parameter is emitted as two uint64_t, never as this struct,
	// because MS x64 passes 16-byte aggregates by reference.
	out << "struct wasm_v128 { std::uint64_t lo; std::uint64_t hi; };\n";
	emitWitOpaqueTypes(out, schema, true);
	for (const std::string& ref : refs)
		out << "struct " << ref << ";\n";
	out << "\nWASM::ModuleInstance* wasmjit_adapter_instance = nullptr;\n\n";
	out << "namespace {\n";
	out << "template <typename Ret, typename... Args>\n";
	out << "Ret callExport(const char* name, Args... args)\n";
	out << "{\n";
	out << "\tif (wasmjit_adapter_instance == nullptr)\n";
	out << "\t\tthrow std::runtime_error(\"wasmjit adapter: no instance\");\n";
	out << "\tauto callable = wasmjit_adapter_instance->exportedFunction(name);\n";
	out << "\tif (!callable)\n";
	out << "\t\tthrow std::runtime_error(std::string(\"wasmjit adapter: missing export \") "
		   "+ name);\n";
	out << "\treturn WASM::callCallable<Ret>(*callable, args...);\n";
	out << "}\n\n";
	out << "template <typename... Args>\n";
	out << "void callExportVoid(const char* name, Args... args)\n";
	out << "{\n";
	out << "\tif (wasmjit_adapter_instance == nullptr)\n";
	out << "\t\tthrow std::runtime_error(\"wasmjit adapter: no instance\");\n";
	out << "\tauto callable = wasmjit_adapter_instance->exportedFunction(name);\n";
	out << "\tif (!callable)\n";
	out << "\t\tthrow std::runtime_error(std::string(\"wasmjit adapter: missing export \") "
		   "+ name);\n";
	out << "\tWASM::callCallable<void>(*callable, args...);\n";
	out << "}\n\n";
	out << "template <typename... Args>\n";
	out << "void callExportWithResults(const char* name, void* results, Args... args)\n";
	out << "{\n";
	out << "\tif (wasmjit_adapter_instance == nullptr)\n";
	out << "\t\tthrow std::runtime_error(\"wasmjit adapter: no instance\");\n";
	out << "\tauto callable = wasmjit_adapter_instance->exportedFunction(name);\n";
	out << "\tif (!callable)\n";
	out << "\t\tthrow std::runtime_error(std::string(\"wasmjit adapter: missing export \") "
		   "+ name);\n";
	out << "\tWASM::callCallableWithResults(*callable, results, args...);\n";
	out << "}\n";
	out << "} // namespace\n\n";
	out << "extern \"C\" {\n";

	forEachFunction(typed, false, [&](const Entry& entry) {
		const std::vector<ValueType>& params = entry.function.params;
		const std::vector<ValueType>& results = entry.function.results;
		const std::string& exportName = entry.name;
		const std::string name = "wasmjit_" + sanitize(exportName);
		out << "\n// H2G export: " << exportComment(entry) << "\n";
		const bool multiValue = results.size() > 1u;
		const std::string ret = results.size() == 1 ? cType(results[0]) : "void";
		out << ret << " " << name << "(";
		if (params.empty() && !multiValue)
			out << "void";
		for (std::size_t i = 0; i < params.size(); ++i) {
			if (i != 0) out << ", ";
			emitCppParam(out, entry, i, params[i]);
		}
		if (multiValue) {
			if (!params.empty()) out << ", ";
			out << "void* result";
		}
		out << ")\n{\n";
		std::string callArgs;
		for (std::size_t i = 0; i < params.size(); ++i) {
			if (i != 0) callArgs += ", ";
			if (isReference(params[i]))
				callArgs += "reinterpret_cast<void*>(" + argumentName(entry, i) + ")";
			else
				if (cType(params[i]) == "wasm_v128") {
					callArgs += argumentName(entry, i) + "_lo, "
						+ argumentName(entry, i) + "_hi";
				} else {
					callArgs += argumentName(entry, i);
				}
		}
		if (multiValue) {
			out << "\tcallExportWithResults(\"" << exportName << "\", result";
			if (!callArgs.empty()) out << ", " << callArgs;
			out << ");\n";
		} else if (results.empty()) {
			out << "\tcallExportVoid(\"" << exportName << "\"";
			if (!callArgs.empty()) out << ", " << callArgs;
			out << ");\n";
		} else if (isReference(results[0])) {
			out << "\treturn reinterpret_cast<" << ret << ">(callExport<void*>(\""
				<< exportName << "\"";
			if (!callArgs.empty()) out << ", " << callArgs;
			out << "));\n";
		} else {
			out << "\treturn callExport<" << ret << ">(\"" << exportName << "\"";
			if (!callArgs.empty()) out << ", " << callArgs;
			out << ");\n";
		}
		out << "}\n";
	});
	out << "\n} // extern \"C\"\n";
	out << nonFunctionNotes(schema);
	return out.str();
}

std::string emitCppComponentSignaturesImpl(const Json& schema, const Schema& typed)
{
	const std::string module = sanitize(typed.module);
	std::string guard = "WASMJIT_GENERATED_COMPONENT_" + module + "_HPP";
	for (char& ch : guard) {
		if (ch >= 'a' && ch <= 'z')
			ch = static_cast<char>(ch - 'a' + 'A');
	}

	std::set<std::string> interfaces;
	std::vector<const Entry*> funcs;
	for (const Entry& entry : typed.imports) {
		if (entry.kind != EntryKind::Function)
			continue;
		if (!entry.module.empty())
			interfaces.insert(entry.module);
		funcs.push_back(&entry);
	}

	std::set<std::string> resources;
	if (schema.contains("types") && schema.at("types").is_array()) {
		const Json document = { { "types", schema.at("types") } };
		std::size_t idx = 0;
		for (const Json& def : schema.at("types")) {
			const std::size_t current = idx++;
			if (!def.is_object() || !def.contains("kind"))
				continue;
			if (def.at("kind").is_string() && def.at("kind").get<std::string>() == "resource") {
				const std::string name = def.contains("witName")
					? def.value("witName", std::string())
					: witTypeDisplayName(document, current);
				if (!name.empty())
					resources.insert(name);
			}
		}
	}

	std::ostringstream out;
	out << "// Generated C++ Component Model signatures from the " << typed.id
		<< " (" << directionName(typed.direction) << ") schema. Do not edit.\n";
	out << "#ifndef " << guard << "\n#define " << guard << "\n\n";
	out << "#include <WasmBase/WasmComponentValue.hpp>\n";
	out << "#include <array>\n#include <cstddef>\n#include <cstdint>\n";
	out << "#include <memory>\n#include <span>\n#include <string>\n#include <string_view>\n#include <variant>\n\n";
	out << "namespace WASM::Bindings::Generated::" << module << " {\n\n";

	// Emit forward declarations then WIT types inside the generated namespace so
	// multiple generated headers never collide and forward references compile cleanly.
	emitWitOpaqueTypes(out, schema, true);
	emitWitCppTypeDefinitions(out, schema);
	out << "\n";

	out << "struct FunctionSpec {\n"
		   "\tstd::string_view interfaceName;\n"
		   "\tstd::string_view name;\n"
		   "\tbool isAsync;\n"
		   "\tstd::size_t paramCount;\n"
		   "\tstd::size_t resultCount;\n"
		   "};\n\n";

	out << "inline constexpr std::array<std::string_view, " << interfaces.size()
		<< "> kInterfaces = {\n";
	for (const std::string& iface : interfaces) {
		out << "\t" << quoteName(iface, false) << ",\n";
	}
	out << "};\n\n";

	out << "inline constexpr std::array<std::string_view, " << resources.size()
		<< "> kResources = {\n";
	for (const std::string& res : resources) {
		out << "\t" << quoteName(res, false) << ",\n";
	}
	out << "};\n\n";

	out << "inline constexpr std::array<FunctionSpec, " << funcs.size()
		<< "> kFunctions = {\n";
	for (const Entry* entry : funcs) {
		const bool isAsync = entry->raw.value("witAsync", false);
		out << "\tFunctionSpec{ " << quoteName(entry->module, false)
			<< ", " << quoteName(entry->name, false)
			<< ", " << (isAsync ? "true" : "false")
			<< ", " << entry->function.params.size()
			<< ", " << entry->function.results.size() << " },\n";
	}
	out << "};\n\n";

	out << "inline bool verifyInterfaceBindings(\n"
		   "\t\tconst WASM::ComponentHostImports& imports,\n"
		   "\t\tstd::string* missingOut = nullptr)\n{\n"
		   "\tfor (const FunctionSpec& spec : kFunctions) {\n"
		   "\t\tconst auto instIt = imports.find(std::string(spec.interfaceName));\n"
		   "\t\tif (instIt == imports.end()\n"
		   "\t\t\t\t|| instIt->second.kind != WASM::ComponentImport::Kind::Instance) {\n"
		   "\t\t\tif (missingOut != nullptr)\n"
		   "\t\t\t\t*missingOut = \"missing interface: \" + std::string(spec.interfaceName);\n"
		   "\t\t\treturn false;\n"
		   "\t\t}\n"
		   "\t\tconst auto& bag = instIt->second.instance;\n"
		   "\t\tif (bag == nullptr || bag->functions.find(std::string(spec.name)) == bag->functions.end()) {\n"
		   "\t\t\tif (missingOut != nullptr)\n"
		   "\t\t\t\t*missingOut = \"missing function: \" + std::string(spec.interfaceName)\n"
		   "\t\t\t\t\t\t+ \"#\" + std::string(spec.name);\n"
		   "\t\t\treturn false;\n"
		   "\t\t}\n"
		   "\t}\n"
		   "\treturn true;\n"
		   "}\n\n";

	out << "} // namespace WASM::Bindings::Generated::" << module << "\n\n";
	out << "#endif // " << guard << "\n";
	return out.str();
}

} // namespace WASM::Bindings::detail
