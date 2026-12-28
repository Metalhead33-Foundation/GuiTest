/**
 * @file ScriptingAltLanguagesTests.cpp
 * @brief End-to-end verification of `Tools/ScriptingGen` Lua/Ruby/Python emitters,
 *        optional `MhScriptingLua`, `MhScriptingRuby`, and `MhScriptingPython` plugins,
 *        their sandboxes, generated engine bindings, and `WASM::HostBridge` adapters.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <DescriptorIr.hpp>
#include <EmitLua.hpp>
#include <EmitPython.hpp>
#include <EmitRuby.hpp>

#include <Euphemy/Io/PhysFS.hpp>
#include <Scripting/ScriptingLib.hpp>
#include <WasmBase/WasmHostBridge.hpp>
#include <WasmBase/WasmModuleInstance.hpp>
#include <WasmBase/WasmRegistryImportResolver.hpp>
#include <WasmBase/WasmRuntime.hpp>
#include <WasmBase/WasmVMContext.hpp>

#ifdef MH_SCRIPTING_HAS_LUA
#include <ElvCoreLua.hpp>
#include <EuphServicesLua.hpp>
#include <HarukaAudioLua.hpp>
#include <LottePresentationLua.hpp>
#include <PhysFsIoLua.hpp>
#include <RandomLua.hpp>
#include <SephaWindowLua.hpp>
#include <Scripting/Lua/LuaCore.hpp>
#include <Scripting/Lua/LuaHostBridge.hpp>
#endif

#ifdef MH_SCRIPTING_HAS_RUBY
#include <ElvCoreRuby.hpp>
#include <EuphServicesRuby.hpp>
#include <HarukaAudioRuby.hpp>
#include <LottePresentationRuby.hpp>
#include <SephaWindowRuby.hpp>
#include <Scripting/Ruby/RubyCore.hpp>
#include <Scripting/Ruby/RubyHostBridge.hpp>
#endif

#ifdef MH_SCRIPTING_HAS_PYTHON
#include <ElvCorePython.hpp>
#include <EuphServicesPython.hpp>
#include <HarukaAudioPython.hpp>
#include <LottePresentationPython.hpp>
#include <SephaWindowPython.hpp>
#include <Scripting/Python/PythonCore.hpp>
#include <Scripting/Python/PythonHostBridge.hpp>
#endif

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

struct TempDir {
	std::filesystem::path path;
	explicit TempDir(const char* prefix)
	{
		static std::atomic<std::uint64_t> counter { 0 };
		path = std::filesystem::temp_directory_path()
			/ (std::string(prefix) + "_" + std::to_string(counter.fetch_add(1)));
		std::filesystem::remove_all(path);
		std::filesystem::create_directories(path);
	}
	~TempDir()
	{
		std::error_code ec;
		std::filesystem::remove_all(path, ec);
	}
};

struct PhysFsMountGuard {
	std::filesystem::path root;
	std::unique_ptr<PhysFS::System> fs;
	explicit PhysFsMountGuard(const std::filesystem::path& dir)
		: root(dir)
	{
		PhysFS::System::init(nullptr);
		fs = std::make_unique<PhysFS::System>();
		fs->mount(root.string().c_str(), "/", false);
	}
	~PhysFsMountGuard()
	{
		fs.reset();
		PhysFS::System::deinit();
	}
};

void writeText(const std::filesystem::path& p, std::string_view content)
{
	std::filesystem::create_directories(p.parent_path());
	std::ofstream out(p, std::ios::binary | std::ios::trunc);
	out.write(content.data(), static_cast<std::streamsize>(content.size()));
	REQUIRE(out.good());
}

std::string readText(const std::filesystem::path& p)
{
	std::ifstream in(p);
	REQUIRE(in.good());
	std::ostringstream ss;
	ss << in.rdbuf();
	return ss.str();
}

bool haveWasmTools()
{
	return std::system("command -v wasm-tools > /dev/null 2>&1") == 0;
}

std::vector<std::byte> assembleWat(std::string_view wat, const char* tag)
{
	TempDir dir(tag);
	const auto watPath = dir.path / "mod.wat";
	const auto wasmPath = dir.path / "mod.wasm";
	writeText(watPath, wat);
	const std::string cmd = "wasm-tools parse \"" + watPath.string() + "\" -o \""
		+ wasmPath.string() + "\" > \"" + (dir.path / "parse.log").string() + "\" 2>&1";
	REQUIRE(std::system(cmd.c_str()) == 0);
	std::ifstream in(wasmPath, std::ios::binary | std::ios::ate);
	REQUIRE(in.good());
	const auto sz = static_cast<std::size_t>(in.tellg());
	in.seekg(0);
	std::vector<std::byte> bytes(sz);
	in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(sz));
	REQUIRE(in.good());
	return bytes;
}

#if defined(MH_SCRIPTING_HAS_LUA) || defined(MH_SCRIPTING_HAS_RUBY) || defined(MH_SCRIPTING_HAS_PYTHON)
struct EngineHostFixture {
	TempDir saveDir;
	Euph::Io::SaveStorage saves;
	Elv::Util::LogBus logBus;
	Elv::Util::MemoryLogSink memLog;
	Elv::Util::RuntimeSettings settings;
	Elv::Input::InputMap inputMap;
	Euph::Loc::Localization loc;
	Euph::Conf::Configuration cfg;
	Hrk::Mixer mixer;
	Hrk::SoundPlayer player;
	Hrk::AudioScene audioScene;
	Lotte::Scene::SceneGraph scene;
	Lotte::Gui::ScreenStack screens;
	Lotte::Gfx::DebugDrawBuffer debugDraw;
	Mh::Scripting::Host::ElvCore::Context elvCtx;
	Mh::Scripting::Host::EuphServices::Context euphCtx;
	Mh::Scripting::Host::HarukaAudio::Context audioCtx;
	Mh::Scripting::Host::LottePresentation::Context lotteCtx;

	explicit EngineHostFixture(const char* prefix)
		: saveDir(prefix)
		, saves(Euph::Io::SaveStorageConfig { saveDir.path.string() })
		, mixer(Hrk::ChannelCount(2), Hrk::InterleavingType::INTERLEAVED,
				Hrk::SampleRate(48000), Hrk::FrameCount(512))
		, player(mixer)
		, audioScene(8)
		, elvCtx { &logBus, &settings, &inputMap }
		, euphCtx { &loc, &cfg, &saves, "en" }
		, audioCtx { nullptr, &mixer, &player, &audioScene, {} }
		, lotteCtx { &scene, &screens, nullptr, &debugDraw }
	{
		logBus.addSink(memLog);
		REQUIRE(settings.declare("r_fov", Elv::Util::SettingValue(90.0)));
		inputMap.pushContext("gameplay");
		loc.insert("greeting", "HelloAlt");
		Lotte::Gui::ScreenEntry screenEntry{};
		screenEntry.id = "hud";
		screens.push(std::move(screenEntry));
		Mh::Scripting::Host::ElvCore::setHost(elvCtx);
		Mh::Scripting::Host::EuphServices::setHost(euphCtx);
		Mh::Scripting::Host::HarukaAudio::setHost(audioCtx);
		Mh::Scripting::Host::LottePresentation::setHost(lotteCtx);
	}

	~EngineHostFixture()
	{
		Mh::Scripting::Host::ElvCore::clearHost();
		Mh::Scripting::Host::EuphServices::clearHost();
		Mh::Scripting::Host::HarukaAudio::clearHost();
		Mh::Scripting::Host::LottePresentation::clearHost();
	}
};
#endif

constexpr std::string_view kExternRefEchoWat = R"(
(module
  (func (export "echo") (param externref) (result externref)
    local.get 0)
)
)";

} // namespace

TEST_CASE("ScriptingGen Lua, Ruby, and Python emitters are deterministic", "[scripting][generator][altlang]")
{
	const std::filesystem::path sample =
		std::filesystem::path(UNITTESTS_SOURCE_ROOT) / "Tools/ScriptingGen/examples/sample_widget.json";
	const auto desc = Mh::ScriptingGen::parseDescriptorJson(readText(sample));

	const std::string luaH1 = Mh::ScriptingGen::emitLuaHeader(desc);
	const std::string luaH2 = Mh::ScriptingGen::emitLuaHeader(desc);
	const std::string luaC = Mh::ScriptingGen::emitLuaSource(desc);
	REQUIRE(luaH1 == luaH2);
	REQUIRE(luaH1.find("register" + desc.module + "LuaModule") != std::string::npos);
	REQUIRE(luaC.find("LuaValueCodec") != std::string::npos);

	const std::string rbH1 = Mh::ScriptingGen::emitRubyHeader(desc);
	const std::string rbH2 = Mh::ScriptingGen::emitRubyHeader(desc);
	const std::string rbC = Mh::ScriptingGen::emitRubySource(desc);
	REQUIRE(rbH1 == rbH2);
	REQUIRE(rbH1.find("register" + desc.module + "RubyModule") != std::string::npos);
	REQUIRE(rbC.find("rb_define_class_under") != std::string::npos);

	const std::string pyH1 = Mh::ScriptingGen::emitPythonHeader(desc);
	const std::string pyH2 = Mh::ScriptingGen::emitPythonHeader(desc);
	const std::string pyC = Mh::ScriptingGen::emitPythonSource(desc);
	REQUIRE(pyH1 == pyH2);
	REQUIRE(pyH1.find("register" + desc.module + "PythonModule") != std::string::npos);
	REQUIRE(pyC.find("PyModule_Create") != std::string::npos);
}

#ifdef MH_SCRIPTING_HAS_LUA
TEST_CASE("MhScriptingLua enforces sandbox, runs generated engine bindings, and bridges Wasm externref",
		  "[scripting][lua]")
{
	REQUIRE(Mh::Scripting::scriptingHasLua());
	TempDir vfsDir("mh_lua_vfs");
	writeText(vfsDir.path / "helper.lua", "return { tag = 'physfs-lua-ok' }");
	PhysFsMountGuard mount(vfsDir.path);
	EngineHostFixture hosts("mh_lua_saves");

	Mh::Scripting::Lua::Core lua(*mount.fs);
	std::string printed;
	lua.setPrintSink([&](std::string_view line) { printed = std::string(line); });

	// Sandbox blocks unsafe libraries, dynamic loaders, bytecode, and traversal.
	REQUIRE(lua.evalBool("return os == nil and io == nil and debug == nil and package == nil"));
	REQUIRE(lua.evalBool("return dofile == nil and loadfile == nil and load == nil and loadstring == nil"));
	REQUIRE_THROWS(lua.eval(std::string_view("\x1bLua\x51\x00", 6), "bytecode.luac"));
	REQUIRE_THROWS(lua.eval("return require('../escape')"));
	REQUIRE(lua.evalString("return require('helper').tag") == "physfs-lua-ok");

	// Register generated engine modules.
	Mh::Scripting::Generated::ElvCore::registerElvCoreLuaModule(lua);
	Mh::Scripting::Generated::EuphServices::registerEuphServicesLuaModule(lua);
	Mh::Scripting::Generated::HarukaAudio::registerHarukaAudioLuaModule(lua);
	Mh::Scripting::Generated::LottePresentation::registerLottePresentationLuaModule(lua);

	lua.eval(R"(
		local msg = EuphServices.locTranslate('greeting')
		print(msg)
		ElvCore.logInfo('lua', msg)
		ElvCore.cvarSetNumber('r_fov', 110)
		EuphServices.cfgSetInt('graphics', 'iWidth', 1600)
		EuphServices.saveWriteText('lua_slot', ElvCore.inputActiveContext())
		HarukaAudio.setMasterVolume(0.6)
		local cue = HarukaAudio.SoundCue.create('sfx/lua_hit.wav')
		cue.volume = 0.75
		assert(cue.path == 'sfx/lua_hit.wav')
		assert(cue.valid == true)
		cue:playAt(7, 1, 2, 3)
		cue:dispose()
		assert(cue.valid == false)
		local node = LottePresentation.SceneNode.create('lua_rig')
		node.visible = false
		node:setPosition(4, 5, 6)
		assert(node.name == 'lua_rig')
		assert(node.visible == false)
		node:dispose()
		LottePresentation.drawDebugLine(0, 0, 0, 1, 1, 1, 1, 0, 0)
	)");
	REQUIRE_THROWS(lua.eval("local bad = HarukaAudio.SoundCue.create('../secret.wav')"));

	REQUIRE(printed == "HelloAlt");
	REQUIRE(hosts.memLog.records.size() == 1u);
	REQUIRE(hosts.memLog.records[0].category == "lua");
	REQUIRE(hosts.memLog.records[0].message == "HelloAlt");
	REQUIRE(hosts.settings.getFloat("r_fov") == Catch::Approx(110.0));
	REQUIRE(hosts.cfg.getSections()["graphics"].getInteger("iWidth", 0) == 1600);
	REQUIRE(Mh::Scripting::Host::EuphServices::saveReadText("lua_slot") == "gameplay");
	REQUIRE(hosts.player.masterVolume() == Catch::Approx(0.6f));
	REQUIRE(hosts.audioScene.voiceCount() == 1u);
	REQUIRE(hosts.scene.childCount() == 1u);
	REQUIRE(hosts.debugDraw.lineCount() > 0u);

	if (haveWasmTools()) {
		const auto wasm = assembleWat(kExternRefEchoWat, "mh_lua_extref");
		Mh::Scripting::Lua::LuaHostBridge bridge(lua.state());
		const WASM::HostBridge hb = bridge.makeBridge();
		WASM::RuntimeConfig rtCfg;
		rtCfg.hostBridge = &hb;
		auto runtime = WASM::Runtime::create("sljit", rtCfg);
		REQUIRE(runtime != nullptr);
		auto module = runtime->loadBytes(wasm);
		REQUIRE(module != nullptr);
		WASM::RegistryImportResolver resolver;
		WASM::ModuleInstance& inst = runtime->instantiate(*module, resolver);

		lua_pushstring(lua.state(), "lua-externref");
		void* handle = bridge.wrapStackValue(-1, inst.context());
		lua_pop(lua.state(), 1);
		REQUIRE(bridge.liveHandleCount() == 1u);

		auto echoFn = inst.exportedFunction("echo");
		REQUIRE(echoFn.has_value());
		void* echoed = WASM::callCallable<void*>(*echoFn, handle);
		REQUIRE(echoed == handle);
		REQUIRE(hb.references.isHostReference(hb.userData, inst.context(), echoed));
		REQUIRE(bridge.pushUnwrappedValue(echoed));
		REQUIRE(std::string(lua_tostring(lua.state(), -1)) == "lua-externref");
		lua_pop(lua.state(), 1);

		hb.references.release(hb.userData, inst.context(), echoed);
		hb.instanceDestroying(hb.userData, inst.context());
		REQUIRE(bridge.liveHandleCount() == 0u);
		bridge.detachState();
	}

	lua.releaseNativeObjects();
}
#endif

#ifdef MH_SCRIPTING_HAS_LUA
TEST_CASE("Migrated PhysFsIo and Random descriptors work in Lua", "[scripting][lua][migrated]")
{
	TempDir vfsDir("mh_lua_migrated");
	writeText(vfsDir.path / "note.txt", "hello-physfs");
	PhysFsMountGuard mount(vfsDir.path);
	Mh::Scripting::Host::PhysFsIo::Context ioCtx { mount.fs.get() };
	Mh::Scripting::Host::PhysFsIo::setHost(ioCtx);

	Mh::Scripting::Lua::Core lua(*mount.fs);
	Mh::Scripting::Generated::PhysFsIo::registerPhysFsIoLuaModule(lua);
	Mh::Scripting::Generated::Random::registerRandomLuaModule(lua);

	lua.eval(R"(
		assert(PhysFsIo.exists('note.txt') == true)
		assert(PhysFsIo.isFile('note.txt') == true)
		assert(PhysFsIo.isDirectory('note.txt') == false)
		local f = PhysFsIo.File.open('note.txt', 'r')
		assert(f:readString() == 'hello-physfs')
		f:dispose()
		local r1 = Random.mt19937.create(12345)
		local r2 = Random.mt19937.create(12345)
		assert(r1:generate() == r2:generate())
		r1:discard(3)
		r2:discard(3)
		assert(r1:generate() == r2:generate())
		r1:dispose()
		r2:dispose()
	)");
	REQUIRE_THROWS(lua.eval("PhysFsIo.exists('../escape')"));
	lua.releaseNativeObjects();
	Mh::Scripting::Host::PhysFsIo::clearHost();
}
#endif

#ifdef MH_SCRIPTING_HAS_RUBY
TEST_CASE("MhScriptingRuby traps errors, runs generated engine bindings, and bridges Wasm externref",
		  "[scripting][ruby]")
{
	REQUIRE(Mh::Scripting::scriptingHasRuby());
	TempDir vfsDir("mh_ruby_vfs");
	writeText(vfsDir.path / "helper.rb", "def self.helper_tag; 'physfs-ruby-ok'; end");
	PhysFsMountGuard mount(vfsDir.path);
	EngineHostFixture hosts("mh_ruby_saves");

	Mh::Scripting::Ruby::Core ruby(*mount.fs);

	// Exception trapping + sandbox enforcement.
	REQUIRE_THROWS(ruby.eval("raise 'boom'"));
	REQUIRE(ruby.evalNumber("20 + 22") == Catch::Approx(42.0));
	REQUIRE_THROWS(ruby.eval("system('echo nope')"));
	REQUIRE_THROWS(ruby.eval("open('/etc/passwd')"));
	REQUIRE_THROWS(ruby.eval("File.read('/etc/passwd')"));
	REQUIRE_THROWS(ruby.eval("mh_require('../escape')"));
	REQUIRE(ruby.evalString("mh_require('helper'); helper_tag") == "physfs-ruby-ok");

	// Register generated engine modules.
	Mh::Scripting::Generated::ElvCore::registerElvCoreRubyModule(ruby);
	Mh::Scripting::Generated::EuphServices::registerEuphServicesRubyModule(ruby);
	Mh::Scripting::Generated::HarukaAudio::registerHarukaAudioRubyModule(ruby);
	Mh::Scripting::Generated::LottePresentation::registerLottePresentationRubyModule(ruby);

	ruby.eval(R"(
		msg = EuphServices.locTranslate('greeting')
		ElvCore.logInfo('ruby', msg)
		ElvCore.cvarSetNumber('r_fov', 102.5)
		EuphServices.cfgSetInt('graphics', 'iWidth', 1280)
		EuphServices.saveWriteText('ruby_slot', ElvCore.inputActiveContext())
		HarukaAudio.setMasterVolume(0.5)
		cue = HarukaAudio::SoundCue.create('sfx/rb_ping.wav')
		cue.volume = 0.9
		raise 'bad path' unless cue.path == 'sfx/rb_ping.wav'
		raise 'expected valid' unless cue.valid
		cue.playAt(9, 1.0, 2.0, 3.0)
		cue.dispose
		raise 'expected invalid' if cue.valid
		node = LottePresentation::SceneNode.create('ruby_rig')
		node.visible = false
		node.setPosition(2.0, 3.0, 4.0)
		raise 'bad name' unless node.name == 'ruby_rig'
		raise 'expected hidden' if node.visible
		node.dispose
		LottePresentation.drawDebugLine(0, 0, 0, 3, 3, 3, 0, 0, 1)
	)");
	REQUIRE_THROWS(ruby.eval("HarukaAudio::SoundCue.create('../secret.wav')"));

	REQUIRE(hosts.memLog.records.size() == 1u);
	REQUIRE(hosts.memLog.records[0].category == "ruby");
	REQUIRE(hosts.memLog.records[0].message == "HelloAlt");
	REQUIRE(hosts.settings.getFloat("r_fov") == Catch::Approx(102.5));
	REQUIRE(hosts.cfg.getSections()["graphics"].getInteger("iWidth", 0) == 1280);
	REQUIRE(Mh::Scripting::Host::EuphServices::saveReadText("ruby_slot") == "gameplay");
	REQUIRE(hosts.player.masterVolume() == Catch::Approx(0.5f));
	REQUIRE(hosts.audioScene.voiceCount() == 1u);
	REQUIRE(hosts.scene.childCount() == 1u);
	REQUIRE(hosts.debugDraw.lineCount() > 0u);

	if (haveWasmTools()) {
		const auto wasm = assembleWat(kExternRefEchoWat, "mh_ruby_extref");
		Mh::Scripting::Ruby::RubyHostBridge bridge;
		const WASM::HostBridge hb = bridge.makeBridge();
		WASM::RuntimeConfig rtCfg;
		rtCfg.hostBridge = &hb;
		auto runtime = WASM::Runtime::create("sljit", rtCfg);
		REQUIRE(runtime != nullptr);
		auto module = runtime->loadBytes(wasm);
		REQUIRE(module != nullptr);
		WASM::RegistryImportResolver resolver;
		WASM::ModuleInstance& inst = runtime->instantiate(*module, resolver);

		const VALUE strVal = rb_utf8_str_new_cstr("ruby-externref");
		void* handle = bridge.wrapValue(strVal, inst.context());
		REQUIRE(bridge.liveHandleCount() == 1u);

		auto echoFn = inst.exportedFunction("echo");
		REQUIRE(echoFn.has_value());
		void* echoed = WASM::callCallable<void*>(*echoFn, handle);
		REQUIRE(echoed == handle);
		REQUIRE(hb.references.isHostReference(hb.userData, inst.context(), echoed));
		const VALUE outVal = bridge.unwrapValue(echoed);
		REQUIRE(std::string(RSTRING_PTR(outVal), static_cast<std::size_t>(RSTRING_LEN(outVal))) == "ruby-externref");

		hb.references.release(hb.userData, inst.context(), echoed);
		hb.instanceDestroying(hb.userData, inst.context());
		REQUIRE(bridge.liveHandleCount() == 0u);
	}

	ruby.releaseNativeObjects();
}
#endif

#ifdef MH_SCRIPTING_HAS_PYTHON
TEST_CASE("MhScriptingPython enforces sandbox, runs generated engine bindings, and bridges Wasm externref",
		  "[scripting][python]")
{
	REQUIRE(Mh::Scripting::scriptingHasPython());
	TempDir vfsDir("mh_py_vfs");
	writeText(vfsDir.path / "helper.py", "TAG = 'physfs-py-ok'\n");
	PhysFsMountGuard mount(vfsDir.path);
	EngineHostFixture hosts("mh_py_saves");

	Mh::Scripting::Python::Core py(*mount.fs);
	std::string printed;
	py.setPrintSink([&](std::string_view line) { printed = std::string(line); });

	// Sandbox blocks dangerous imports, builtins, introspection escapes, and traversal.
	REQUIRE_THROWS(py.eval("import os"));
	REQUIRE_THROWS(py.eval("import subprocess"));
	REQUIRE_THROWS(py.eval("open('/etc/passwd')"));
	REQUIRE_THROWS(py.eval("eval('1+1')"));
	REQUIRE_THROWS(py.eval("exec('x=1')"));
	REQUIRE_THROWS(py.eval("().__class__.__bases__[0].__subclasses__()"));
	REQUIRE_THROWS(py.eval("__import__('../escape')"));
	py.eval("import helper");
	REQUIRE(py.evalString("helper.TAG") == "physfs-py-ok");

	// Register generated engine modules.
	Mh::Scripting::Generated::ElvCore::registerElvCorePythonModule(py);
	Mh::Scripting::Generated::EuphServices::registerEuphServicesPythonModule(py);
	Mh::Scripting::Generated::HarukaAudio::registerHarukaAudioPythonModule(py);
	Mh::Scripting::Generated::LottePresentation::registerLottePresentationPythonModule(py);

	py.eval(R"(
msg = EuphServices.locTranslate('greeting')
print(msg)
ElvCore.logInfo('python', msg)
ElvCore.cvarSetNumber('r_fov', 98.5)
EuphServices.cfgSetInt('graphics', 'iWidth', 1440)
EuphServices.saveWriteText('py_slot', ElvCore.inputActiveContext())
HarukaAudio.setMasterVolume(0.35)
cue = HarukaAudio.SoundCue.create('sfx/py_chime.wav')
cue.volume = 0.65
assert cue.path == 'sfx/py_chime.wav'
assert cue.valid is True
cue.playAt(11, 1.0, 2.0, 3.0)
cue.dispose()
assert cue.valid is False
node = LottePresentation.SceneNode.create('py_rig')
node.visible = False
node.setPosition(5.0, 6.0, 7.0)
assert node.name == 'py_rig'
assert node.visible is False
node.dispose()
LottePresentation.drawDebugLine(0, 0, 0, 4, 4, 4, 1, 1, 0)
)");
	REQUIRE_THROWS(py.eval("HarukaAudio.SoundCue.create('../secret.wav')"));

	REQUIRE(printed == "HelloAlt");
	REQUIRE(hosts.memLog.records.size() == 1u);
	REQUIRE(hosts.memLog.records[0].category == "python");
	REQUIRE(hosts.memLog.records[0].message == "HelloAlt");
	REQUIRE(hosts.settings.getFloat("r_fov") == Catch::Approx(98.5));
	REQUIRE(hosts.cfg.getSections()["graphics"].getInteger("iWidth", 0) == 1440);
	REQUIRE(Mh::Scripting::Host::EuphServices::saveReadText("py_slot") == "gameplay");
	REQUIRE(hosts.player.masterVolume() == Catch::Approx(0.35f));
	REQUIRE(hosts.audioScene.voiceCount() == 1u);
	REQUIRE(hosts.scene.childCount() == 1u);
	REQUIRE(hosts.debugDraw.lineCount() > 0u);

	if (haveWasmTools()) {
		const auto wasm = assembleWat(kExternRefEchoWat, "mh_py_extref");
		Mh::Scripting::Python::PythonHostBridge bridge;
		const WASM::HostBridge hb = bridge.makeBridge();
		WASM::RuntimeConfig rtCfg;
		rtCfg.hostBridge = &hb;
		auto runtime = WASM::Runtime::create("sljit", rtCfg);
		REQUIRE(runtime != nullptr);
		auto module = runtime->loadBytes(wasm);
		REQUIRE(module != nullptr);
		WASM::RegistryImportResolver resolver;
		WASM::ModuleInstance& inst = runtime->instantiate(*module, resolver);

		PyObject* pyStr = PyUnicode_FromString("python-externref");
		void* handle = bridge.wrapValue(pyStr, inst.context());
		Py_DECREF(pyStr);
		REQUIRE(bridge.liveHandleCount() == 1u);

		auto echoFn = inst.exportedFunction("echo");
		REQUIRE(echoFn.has_value());
		void* echoed = WASM::callCallable<void*>(*echoFn, handle);
		REQUIRE(echoed == handle);
		REQUIRE(hb.references.isHostReference(hb.userData, inst.context(), echoed));
		PyObject* outObj = bridge.unwrapValue(echoed);
		REQUIRE(std::string(PyUnicode_AsUTF8(outObj)) == "python-externref");
		Py_DECREF(outObj);

		hb.references.release(hb.userData, inst.context(), echoed);
		hb.instanceDestroying(hb.userData, inst.context());
		REQUIRE(bridge.liveHandleCount() == 0u);
	}

	py.releaseNativeObjects();
}
#endif
