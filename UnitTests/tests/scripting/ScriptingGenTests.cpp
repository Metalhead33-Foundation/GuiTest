#include <catch2/catch_test_macros.hpp>

#include <DescriptorIr.hpp>
#include <EmitQuickJs.hpp>
#include <EmitTypeScript.hpp>
#include <EmitWasmJit.hpp>
#include <EmitConformanceTests.hpp>
#include <JS/Wrappers/Io/IoHost.hpp>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>

namespace {

std::string readSampleDescriptor()
{
	const std::filesystem::path path = std::filesystem::path(UNITTESTS_SOURCE_ROOT)
		/ "Tools" / "ScriptingGen" / "examples" / "sample_widget.json";
	std::ifstream file(path);
	REQUIRE(file.good());
	std::ostringstream ss;
	ss << file.rdbuf();
	return ss.str();
}

} // namespace

TEST_CASE("ScriptingGen parses, validates and round-trips type expressions", "[scripting][generator][phase3]")
{
	using namespace Mh::ScriptingGen;

	REQUIRE(formatTypeRef(parseTypeRef("bool")) == "bool");
	REQUIRE(formatTypeRef(parseTypeRef("optional<string>")) == "optional<string>");
	REQUIRE(formatTypeRef(parseTypeRef("array<f32, 4>")) == "array<f32, 4>");
	REQUIRE(formatTypeRef(parseTypeRef("map<string, vector<enum:Align>>")) == "map<string, vector<enum:Align>>");
	REQUIRE(formatTypeRef(parseTypeRef("object:CheckBox")) == "object:CheckBox");
	REQUIRE(formatTypeRef(parseTypeRef("delegate:Model")) == "delegate:Model");
	REQUIRE_THROWS_AS(parseTypeRef("array<f32, 0>"), std::runtime_error);
	REQUIRE_THROWS_AS(parseTypeRef("bogus:Thing"), std::runtime_error);
	REQUIRE_THROWS_AS(parseTypeRef("optional<i32, i32>"), std::runtime_error);

	const ModuleDescriptor desc = parseDescriptorJson(readSampleDescriptor());
	REQUIRE(desc.schema == "mh.scripting/1");
	REQUIRE(desc.module == "Demo");
	REQUIRE(desc.enums.size() == 1);
	REQUIRE(desc.flags.size() == 1);
	REQUIRE(desc.values.size() == 1);
	REQUIRE(desc.objects.size() == 1);
	REQUIRE(desc.delegates.size() == 1);
	REQUIRE(desc.functions.size() == 1);
}

TEST_CASE("ScriptingGen enforces mh.scripting/1 validation rules", "[scripting][generator][phase3]")
{
	using Mh::ScriptingGen::parseDescriptorJson;

	// Wrong schema version
	REQUIRE_THROWS_AS(parseDescriptorJson(R"({
		"schema": "mh.scripting/99", "module": "X", "cppNamespace": "X"
	})"), std::runtime_error);

	// Duplicate member name
	REQUIRE_THROWS_AS(parseDescriptorJson(R"({
		"schema": "mh.scripting/1", "module": "X", "cppNamespace": "X",
		"objects": [{
			"name": "Box", "cppType": "X::Box",
			"properties": [{ "name": "foo", "type": "i32", "cppGet": "foo" }],
			"methods": [{ "name": "foo", "params": [], "returns": "i32" }]
		}]
	})"), std::runtime_error);

	// Unresolved type reference
	REQUIRE_THROWS_AS(parseDescriptorJson(R"({
		"schema": "mh.scripting/1", "module": "X", "cppNamespace": "X",
		"functions": [{ "name": "f", "params": [{ "name": "a", "type": "enum:Missing" }], "returns": "void" }]
	})"), std::runtime_error);

	// Forbidden background finalizer
	REQUIRE_THROWS_AS(parseDescriptorJson(R"({
		"schema": "mh.scripting/1", "module": "X", "cppNamespace": "X",
		"objects": [{ "name": "Box", "cppType": "X::Box", "finalize": "background" }]
	})"), std::runtime_error);

	// Reserved member name
	REQUIRE_THROWS_AS(parseDescriptorJson(R"({
		"schema": "mh.scripting/1", "module": "X", "cppNamespace": "X",
		"objects": [{
			"name": "Box", "cppType": "X::Box",
			"methods": [{ "name": "dispose", "params": [], "returns": "void" }]
		}]
	})"), std::runtime_error);

	// Default value mismatch
	REQUIRE_THROWS_AS(parseDescriptorJson(R"({
		"schema": "mh.scripting/1", "module": "X", "cppNamespace": "X",
		"objects": [{
			"name": "Box", "cppType": "X::Box",
			"constructors": [{
				"name": "create",
				"optionsBag": { "fields": [{ "name": "count", "type": "i32", "default": "not-an-int" }] }
			}]
		}]
	})"), std::runtime_error);

	// Forbidden layout keys (EN-8 / EN-9)
	REQUIRE_THROWS_AS(parseDescriptorJson(R"({
		"schema": "mh.scripting/1", "module": "X", "cppNamespace": "X",
		"objects": [{ "name": "Box", "cppType": "X::Box", "sizeof": 64 }]
	})"), std::runtime_error);

	REQUIRE_THROWS_AS(parseDescriptorJson(R"({
		"schema": "mh.scripting/1", "module": "X", "cppNamespace": "X",
		"objects": [{
			"name": "Box", "cppType": "X::Box",
			"properties": [{ "name": "w", "type": "i32", "cppGet": "w", "offset": 4 }]
		}]
	})"), std::runtime_error);

	// Out-of-range dropArgs index
	REQUIRE_THROWS_AS(parseDescriptorJson(R"({
		"schema": "mh.scripting/1", "module": "X", "cppNamespace": "X",
		"objects": [{
			"name": "Box", "cppType": "X::Box",
			"signals": [{ "name": "changed", "cppMember": "changed", "cppArgs": ["bool"], "project": { "dropArgs": [2] } }]
		}]
	})"), std::runtime_error);
}

TEST_CASE("ScriptingGen emits deterministic direct-QuickJS, TypeScript and wasmjit.binding/2 outputs", "[scripting][generator][phase3]")
{
	using namespace Mh::ScriptingGen;

	const ModuleDescriptor desc = parseDescriptorJson(readSampleDescriptor());

	// Direct-QuickJS header & source (zero JsCompat!)
	const std::string hpp1 = emitQuickJsHeader(desc);
	const std::string hpp2 = emitQuickJsHeader(desc);
	const std::string cpp1 = emitQuickJsSource(desc);
	const std::string cpp2 = emitQuickJsSource(desc);
	REQUIRE(hpp1 == hpp2);
	REQUIRE(cpp1 == cpp2);
	REQUIRE(hpp1.find("JsCompat") == std::string::npos);
	REQUIRE(cpp1.find("JsCompat") == std::string::npos);
	REQUIRE(hpp1.find("<Scripting/QuickJS/JsBindingRuntime.hpp>") != std::string::npos);
	REQUIRE(hpp1.find("EnumTraits<::Demo::Align>") != std::string::npos);
	REQUIRE(hpp1.find("FlagsTraits<::Demo::WidgetFlags>") != std::string::npos);
	REQUIRE(hpp1.find("QjsValueCodec<::Demo::Padding>") != std::string::npos);
	REQUIRE(hpp1.find("ItemModelDelegateQuickJsAdapter") != std::string::npos);
	REQUIRE(hpp1.find("registerDemoQuickJsModule") != std::string::npos);
	REQUIRE(cpp1.find("QjsOptionsReader") != std::string::npos);
	REQUIRE(cpp1.find("connectProjectedQjsSignal") != std::string::npos);
	REQUIRE(cpp1.find("qjsCallMethodWithDefaults") != std::string::npos);
	REQUIRE(cpp1.find("qjsCallGetter") != std::string::npos);
	REQUIRE(cpp1.find("qjsCallSetter") != std::string::npos);
	REQUIRE(cpp1.find("qjsDisposeMethod") != std::string::npos);
	REQUIRE(cpp1.find("qjsValidGetter") != std::string::npos);

	// TypeScript .d.ts
	const std::string dts = emitTypeScriptDeclarations(desc);
	REQUIRE(dts.find("declare module 'Demo'") != std::string::npos);
	REQUIRE(dts.find("export type Align = 'start' | 'center' | 'end';") != std::string::npos);
	REQUIRE(dts.find("export interface CheckBoxOptions") != std::string::npos);
	REQUIRE(dts.find("readonly valid: boolean;") != std::string::npos);
	REQUIRE(dts.find("dispose(): void;") != std::string::npos);
	REQUIRE(dts.find("bump(delta: number, scale?: number): number;") != std::string::npos);
	REQUIRE(dts.find("onChange?: (arg0: boolean) => void;") != std::string::npos);
	REQUIRE(dts.find("export interface ItemModelDelegate") != std::string::npos);
	REQUIRE(dts.find("export function add(a: number, b?: number): number;") != std::string::npos);

	// WasmJIT handle mode
	const auto handleJson = nlohmann::ordered_json::parse(emitWasmJitSchemaJson(desc, WasmSelfPreference::Handle));
	REQUIRE(handleJson.at("schema") == "wasmjit.binding/2");
	REQUIRE(handleJson.at("direction") == "g2h");
	REQUIRE(handleJson.at("objects").size() == 1);
	const auto& hObj = handleJson.at("objects").at(0);
	REQUIRE(hObj.at("self") == "handle");
	REQUIRE_FALSE(hObj.contains("destructor"));
	REQUIRE(hObj.at("fields").empty());
	REQUIRE(hObj.at("constructors").at(0).at("argNames").size() == 3);
	REQUIRE(hObj.at("properties").at(0).at("get") == "get_checked");
	REQUIRE(hObj.at("properties").at(0).at("set") == "set_checked");

	// WasmJIT externref mode
	const auto extJson = nlohmann::ordered_json::parse(emitWasmJitSchemaJson(desc, WasmSelfPreference::ExternRef));
	const auto& eObj = extJson.at("objects").at(0);
	REQUIRE(eObj.at("self") == "externref");
	REQUIRE(eObj.at("destructor") == "dispose");

	// WasmJIT host glue with live WASM::nativeImport thunks
	const std::string host = emitWasmJitHostGlue(desc, WasmSelfPreference::Handle);
	REQUIRE(host.find("DemoWasmHostBindings") != std::string::npos);
	REQUIRE(host.find("CheckBoxEntry") != std::string::npos);
	REQUIRE(host.find("registerImports(") != std::string::npos);
	REQUIRE(host.find("WASM::nativeImport<&thunk_") != std::string::npos);
}

TEST_CASE("ScriptingGen emits deterministic Catch2 conformance tests for sample and Sandbox descriptors", "[scripting][generator][phase6]")
{
	using namespace Mh::ScriptingGen;

	const ModuleDescriptor sampleDesc = parseDescriptorJson(readSampleDescriptor());
	const std::string c1 = emitConformanceTests(sampleDesc, WasmSelfPreference::Handle);
	const std::string c2 = emitConformanceTests(sampleDesc, WasmSelfPreference::Handle);
	REQUIRE(c1 == c2);
	REQUIRE(c1.find("JsCompat") == std::string::npos);
	REQUIRE(c1.find("nlohmann/json") == std::string::npos);
	REQUIRE(c1.find("Demo conformance: signature and ABI parity across runtimes") != std::string::npos);
	REQUIRE(c1.find("Demo conformance: ownership, finalizer teardown, cycle release, and stale handles") != std::string::npos);
	REQUIRE(c1.find("Demo conformance: signal projection and dispatch parity") != std::string::npos);
	REQUIRE(c1.find("Demo conformance: continuations, multi-agent isolation, and error propagation") != std::string::npos);
	REQUIRE(c1.find("runQuickJsOwnershipProbe<Mh::Scripting::Qjs::NativeOwnership::Shared>(\"Demo_CheckBox\")") != std::string::npos);
	REQUIRE(c1.find("runQuickJsSignalProbe(\"onChange\", true)") != std::string::npos);

	const std::filesystem::path descDir = std::filesystem::path(UNITTESTS_SOURCE_ROOT)
		/ "Sandbox" / "JS" / "Descriptors";
	for (const char* name : { "Localization.json", "IO.json", "Audio.json" }) {
		std::ifstream file(descDir / name);
		REQUIRE(file.good());
		std::ostringstream ss;
		ss << file.rdbuf();
		const ModuleDescriptor desc = parseDescriptorJson(ss.str());
		const std::string emitted = emitConformanceTests(desc);
		REQUIRE(emitted == emitConformanceTests(desc));
		REQUIRE(emitted.find("JsCompat") == std::string::npos);
		REQUIRE(emitted.find("nlohmann/json") == std::string::npos);
		REQUIRE(emitted.find(desc.module + " conformance: signature and ABI parity across runtimes") != std::string::npos);
		REQUIRE(emitted.find(desc.module + " conformance: ownership, finalizer teardown, cycle release, and stale handles") != std::string::npos);
		REQUIRE(emitted.find(desc.module + " conformance: signal projection and dispatch parity") != std::string::npos);
		REQUIRE(emitted.find(desc.module + " conformance: continuations, multi-agent isolation, and error propagation") != std::string::npos);
	}
}

TEST_CASE("ScriptingGen validates real Sandbox mh.scripting/1 descriptors and postInit emission", "[scripting][generator][phase4]")
{
	using namespace Mh::ScriptingGen;

	const std::filesystem::path descDir = std::filesystem::path(UNITTESTS_SOURCE_ROOT)
		/ "Sandbox" / "JS" / "Descriptors";
	for (const char* name : { "Localization.json", "IO.json", "Audio.json" }) {
		std::ifstream file(descDir / name);
		REQUIRE(file.good());
		std::ostringstream ss;
		ss << file.rdbuf();
		const ModuleDescriptor desc = parseDescriptorJson(ss.str());
		const std::string hpp = emitQuickJsHeader(desc);
		const std::string cpp = emitQuickJsSource(desc);
		REQUIRE(hpp.find("JsCompat") == std::string::npos);
		REQUIRE(cpp.find("JsCompat") == std::string::npos);
		if (std::string(name) == "Audio.json") {
			REQUIRE(cpp.find("instance->attachToMixer();") != std::string::npos);
		}
		const auto schema = nlohmann::ordered_json::parse(emitWasmJitSchemaJson(desc));
		REQUIRE(schema.at("schema") == "wasmjit.binding/2");
	}
}

TEST_CASE("ScriptingGen emits Wasm::Delegate host glue for module delegates", "[scripting][generator][wasm][delegate]")
{
	using namespace Mh::ScriptingGen;

	const ModuleDescriptor sampleDesc = parseDescriptorJson(readSampleDescriptor());
	const std::string glue1 = emitWasmJitHostGlue(sampleDesc, WasmSelfPreference::Handle);
	const std::string glue2 = emitWasmJitHostGlue(sampleDesc, WasmSelfPreference::Handle);
	REQUIRE(glue1 == glue2);
	REQUIRE(glue1.find("#include <Scripting/Wasm/WasmDelegate.hpp>") != std::string::npos);
	REQUIRE(glue1.find("DelegateEntry kDemoDelegates[]") != std::string::npos);
	REQUIRE(glue1.find("delegates()") != std::string::npos);
	REQUIRE(glue1.find("makeItemModelDelegateDelegate(") != std::string::npos);
}

namespace {

class DummyNonPhysFsSystem final : public Elv::Io::System {
public:
	Elv::Io::Device* open(const char*, Elv::Io::Mode) override { return nullptr; }
	Elv::Io::uDevice openUnique(const char*, Elv::Io::Mode, std::pmr::memory_resource*) override { return {}; }
	Elv::Io::sDevice openShared(const char*, Elv::Io::Mode, std::pmr::memory_resource*) override { return {}; }
	bool exists(const char*) override { return false; }
	char separator() const override { return '/'; }
	void enumerate(const char*, bool, FilenameCallback) override {}
	void enumerate(const char*, FilesystemCallback) override {}
	bool isDirectory(const char*) override { return false; }
	bool isSymlink(const char*) override { return false; }
	bool isFile(const char*) override { return false; }
	bool mkdir(const char*) override { return false; }
	bool remove(const char*) override { return false; }
};

} // namespace

TEST_CASE("Sandboxed script IO enforces PhysFS-only backend and rejects path traversal", "[scripting][io][phase4]")
{
	REQUIRE_NOTHROW(Sandbox::JsIo::validateSandboxPath("localization/english/ui.yml"));
	REQUIRE_NOTHROW(Sandbox::JsIo::validateSandboxPath("/gfx/button.png"));
	REQUIRE_NOTHROW(Sandbox::JsIo::validateSandboxPath("a..b/file.txt"));
	REQUIRE_THROWS_AS(Sandbox::JsIo::validateSandboxPath(""), std::invalid_argument);
	REQUIRE_THROWS_AS(Sandbox::JsIo::validateSandboxPath("../secret"), std::invalid_argument);
	REQUIRE_THROWS_AS(Sandbox::JsIo::validateSandboxPath("gfx/../../etc/passwd"), std::invalid_argument);
	REQUIRE_THROWS_AS(Sandbox::JsIo::validateSandboxPath("a\\b"), std::invalid_argument);
	REQUIRE_THROWS_AS(Sandbox::JsIo::validateSandboxPath("file:///etc/passwd"), std::invalid_argument);
	REQUIRE_THROWS_AS(Sandbox::JsIo::validateSandboxPath("C:/Windows/System32"), std::invalid_argument);
	REQUIRE_THROWS_AS(Sandbox::JsIo::validateSandboxPath(std::string_view("a\0b", 3)), std::invalid_argument);

	DummyNonPhysFsSystem fakeIo;
	Sandbox::ScriptHost host(fakeIo, nullptr);
	Sandbox::JsIo::setHost(host);
	REQUIRE_THROWS_AS(Sandbox::JsIo::requirePhysFs(&host), std::runtime_error);
	REQUIRE_THROWS_AS(Sandbox::JsIo::exists("localization/english/ui.yml"), std::runtime_error);
	REQUIRE_THROWS_AS(Sandbox::JsIo::isFile("localization/english/ui.yml"), std::runtime_error);
	REQUIRE_THROWS_AS(Sandbox::JsIo::isDirectory("localization"), std::runtime_error);
	REQUIRE_THROWS_AS(Sandbox::JsIo::FileHandle("localization/english/ui.yml"), std::runtime_error);
	REQUIRE_THROWS_AS(Sandbox::JsIo::requirePhysFs(nullptr), std::runtime_error);
	Mh::Scripting::Host::PhysFsIo::clearHost();
}
