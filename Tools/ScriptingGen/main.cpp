#include "DescriptorIr.hpp"
#include "EmitQuickJs.hpp"
#include "EmitLua.hpp"
#include "EmitRuby.hpp"
#include "EmitPython.hpp"
#include "EmitTypeScript.hpp"
#include "EmitWasmJit.hpp"
#include "EmitConformanceTests.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>

namespace {

void printUsage(std::ostream& out)
{
	out << "usage: ScriptingGen <descriptor.json> [options]\n"
		   "  --validate-only            parse and validate descriptor without emitting output\n"
		   "  --emit quickjs-hpp|quickjs-cpp|lua-hpp|lua-cpp|ruby-hpp|ruby-cpp|python-hpp|python-cpp|dts|wasm-schema|wasm-host|conformance-tests|all\n"
		   "                             target output to generate (default: all)\n"
		   "  --wasm-self handle|externref\n"
		   "                             receiver mode for objects declaring wasmSelf: 'both'\n"
		   "                             (default: handle)\n"
		   "  --output FILE              write a single emitted target to FILE (default: stdout)\n"
		   "  --out-dir DIR              write all targets into DIR\n"
		   "  --help                     show this help message\n";
}

std::string readTextFile(const std::filesystem::path& path)
{
	std::ifstream file(path);
	if (!file) {
		throw std::runtime_error("Failed to open input descriptor: " + path.string());
	}
	std::ostringstream buffer;
	buffer << file.rdbuf();
	return buffer.str();
}

void writeTextFile(const std::filesystem::path& path, const std::string& text)
{
	if (path.has_parent_path()) {
		std::filesystem::create_directories(path.parent_path());
	}
	std::ofstream file(path, std::ios::trunc);
	if (!file) {
		throw std::runtime_error("Failed to write output file: " + path.string());
	}
	file << text;
}

} // namespace

int main(int argc, char** argv)
{
	std::string inputPath;
	std::string emit = "all";
	std::string outputPath;
	std::string outDir;
	bool validateOnly = false;
	Mh::ScriptingGen::WasmSelfPreference wasmSelf = Mh::ScriptingGen::WasmSelfPreference::Handle;

	for (int i = 1; i < argc; ++i) {
		const std::string_view arg = argv[i];
		if (arg == "--help" || arg == "-h") {
			printUsage(std::cout);
			return 0;
		}
		if (arg == "--validate-only") {
			validateOnly = true;
		} else if (arg == "--emit" && i + 1 < argc) {
			emit = argv[++i];
		} else if (arg == "--output" && i + 1 < argc) {
			outputPath = argv[++i];
		} else if (arg == "--out-dir" && i + 1 < argc) {
			outDir = argv[++i];
		} else if (arg == "--wasm-self" && i + 1 < argc) {
			const std::string_view val = argv[++i];
			if (val == "handle") wasmSelf = Mh::ScriptingGen::WasmSelfPreference::Handle;
			else if (val == "externref") wasmSelf = Mh::ScriptingGen::WasmSelfPreference::ExternRef;
			else {
				std::cerr << "ScriptingGen: unknown --wasm-self value '" << val << "'\n";
				return 2;
			}
		} else if (!arg.empty() && arg.front() == '-') {
			std::cerr << "ScriptingGen: unknown option '" << arg << "'\n";
			printUsage(std::cerr);
			return 2;
		} else if (inputPath.empty()) {
			inputPath = std::string(arg);
		} else {
			std::cerr << "ScriptingGen: unexpected extra argument '" << arg << "'\n";
			return 2;
		}
	}

	if (inputPath.empty()) {
		printUsage(std::cerr);
		return 2;
	}

	try {
		const std::string jsonText = readTextFile(inputPath);
		const Mh::ScriptingGen::ModuleDescriptor desc = Mh::ScriptingGen::parseDescriptorJson(jsonText);

		if (validateOnly) {
			std::cout << "ScriptingGen: '" << desc.module << "' is valid ("
					  << desc.objects.size() << " object(s), "
					  << desc.delegates.size() << " delegate(s), "
					  << desc.functions.size() << " function(s))\n";
			return 0;
		}

		auto emitOne = [&](std::string_view target) -> std::string {
			if (target == "quickjs-hpp") return Mh::ScriptingGen::emitQuickJsHeader(desc);
			if (target == "quickjs-cpp") return Mh::ScriptingGen::emitQuickJsSource(desc);
			if (target == "lua-hpp") return Mh::ScriptingGen::emitLuaHeader(desc);
			if (target == "lua-cpp") return Mh::ScriptingGen::emitLuaSource(desc);
			if (target == "ruby-hpp") return Mh::ScriptingGen::emitRubyHeader(desc);
			if (target == "ruby-cpp") return Mh::ScriptingGen::emitRubySource(desc);
			if (target == "python-hpp") return Mh::ScriptingGen::emitPythonHeader(desc);
			if (target == "python-cpp") return Mh::ScriptingGen::emitPythonSource(desc);
			if (target == "dts") return Mh::ScriptingGen::emitTypeScriptDeclarations(desc);
			if (target == "wasm-schema") return Mh::ScriptingGen::emitWasmJitSchemaJson(desc, wasmSelf);
			if (target == "wasm-host") return Mh::ScriptingGen::emitWasmJitHostGlue(desc, wasmSelf);
			if (target == "conformance-tests") return Mh::ScriptingGen::emitConformanceTests(desc, wasmSelf);
			throw std::runtime_error("Unknown --emit target '" + std::string(target) + "'");
		};

		if (emit == "all") {
			if (outDir.empty()) {
				std::cerr << "ScriptingGen: --emit all requires --out-dir DIR\n";
				return 2;
			}
			const std::filesystem::path dir(outDir);
			writeTextFile(dir / (desc.module + "QuickJs.hpp"), Mh::ScriptingGen::emitQuickJsHeader(desc));
			writeTextFile(dir / (desc.module + "QuickJs.cpp"), Mh::ScriptingGen::emitQuickJsSource(desc));
			writeTextFile(dir / (desc.module + ".d.ts"), Mh::ScriptingGen::emitTypeScriptDeclarations(desc));
			writeTextFile(dir / (desc.module + ".wasmjit.json"), Mh::ScriptingGen::emitWasmJitSchemaJson(desc, wasmSelf));
			writeTextFile(dir / (desc.module + "WasmHost.hpp"), Mh::ScriptingGen::emitWasmJitHostGlue(desc, wasmSelf));
			writeTextFile(dir / (desc.module + "ConformanceTests.cpp"), Mh::ScriptingGen::emitConformanceTests(desc, wasmSelf));
			std::cout << "ScriptingGen: emitted 6 artifacts for '" << desc.module << "' into " << dir.string() << "\n";
			return 0;
		}

		const std::string output = emitOne(emit);
		if (!outputPath.empty()) {
			writeTextFile(outputPath, output);
		} else {
			std::cout << output;
		}
		return 0;
	} catch (const std::exception& e) {
		std::cerr << "ScriptingGen error: " << e.what() << "\n";
		return 1;
	}
}
