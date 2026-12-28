/**
 * @file ScriptingEngineBindingsTests.cpp
 * @brief End-to-end verification of ScriptingGen-generated QuickJS and live WasmJIT
 *        bindings for ElvCore, EuphServices, HarukaAudio, and LottePresentation.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <ElvCoreWasmHost.hpp>
#include <EuphServicesWasmHost.hpp>
#include <HarukaAudioWasmHost.hpp>
#include <LottePresentationWasmHost.hpp>

#ifdef MH_SCRIPTING_HAS_QUICKJS
#include <ElvCoreQuickJs.hpp>
#include <EuphServicesQuickJs.hpp>
#include <HarukaAudioQuickJs.hpp>
#include <LottePresentationQuickJs.hpp>
#include <Scripting/QuickJS/JsCore.hpp>
#endif

#include <Elvavena/Io/ElvIoSystem.hpp>
#include <Euphemy/Io/EuphConstBufferDevice.hpp>
#include <Euphemy/Io/PhysFS.hpp>
#include <Lotte/Gui/Core/LteKaldiGuiRenderer.hpp>
#include <Scripting/Wasm/Wasi/WasiHost.hpp>
#include <WasmBase/WasmMemory.hpp>
#include <WasmBase/WasmModuleInstance.hpp>
#include <WasmBase/WasmRegistryImportResolver.hpp>
#include <WasmBase/WasmRuntime.hpp>
#include <WasmBase/WasmVMContext.hpp>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <span>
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

class DummyIo final : public Elv::Io::System {
public:
	std::string mainScript;
	Elv::Io::Device* open(const char* path, Elv::Io::Mode mode) override
	{
		if (path == nullptr || mode != Elv::Io::Mode::READ || mainScript.empty()) return nullptr;
		const std::string_view p(path);
		if (p != "scripts/main.js" && p != "/scripts/main.js" && p != "main.js") return nullptr;
		auto bytes = std::span<const std::byte>(
			reinterpret_cast<const std::byte*>(mainScript.data()), mainScript.size());
		return new Euph::Io::ConstBufferDevice(bytes);
	}
	Elv::Io::uDevice openUnique(const char* path, Elv::Io::Mode mode, std::pmr::memory_resource* mr) override
	{
		if (path == nullptr || mode != Elv::Io::Mode::READ || mainScript.empty()) return {};
		const std::string_view p(path);
		if (p != "scripts/main.js" && p != "/scripts/main.js" && p != "main.js") return {};
		auto bytes = std::span<const std::byte>(
			reinterpret_cast<const std::byte*>(mainScript.data()), mainScript.size());
		return Elv::Util::pmr_make_unique<Euph::Io::ConstBufferDevice>(mr, bytes);
	}
	Elv::Io::sDevice openShared(const char* path, Elv::Io::Mode mode, std::pmr::memory_resource* mr) override
	{
		(void)mr;
		if (auto* d = open(path, mode)) {
			return Elv::Io::sDevice(d);
		}
		return {};
	}
	bool exists(const char* path) override
	{
		if (path == nullptr || mainScript.empty()) return false;
		const std::string_view p(path);
		return p == "scripts/main.js" || p == "/scripts/main.js" || p == "main.js";
	}
	char separator() const override { return '/'; }
	void enumerate(const char*, bool, FilenameCallback) override {}
	void enumerate(const char*, FilesystemCallback) override {}
	bool isDirectory(const char*) override { return false; }
	bool isSymlink(const char*) override { return false; }
	bool isFile(const char* p) override { return exists(p); }
	bool mkdir(const char*) override { return false; }
	bool remove(const char*) override { return false; }
};

class RecordingDevice final : public Kld::Device {
public:
	RecordingDevice()
	{
		caps_.version = Kld::KaldiHalVersion1_0;
		caps_.clipSpaceYAxis = Kld::ClipSpaceYAxis::Down;
	}
	const Kld::HalCapabilities& capabilities() const override { return caps_; }
	Kld::HalStatus processCommandQueue(std::span<const Kld::GfxOp>) override { return Kld::HalOk; }
private:
	Kld::HalCapabilities caps_ = Kld::halCapabilitiesNone();
};

bool haveWasmTools()
{
	return std::system("command -v wasm-tools > /dev/null 2>&1") == 0;
}

std::vector<std::byte> assembleWat(std::string_view wat, const char* tag)
{
	TempDir dir(tag);
	const auto watPath = dir.path / "mod.wat";
	const auto wasmPath = dir.path / "mod.wasm";
	{
		std::ofstream out(watPath, std::ios::binary | std::ios::trunc);
		out.write(wat.data(), static_cast<std::streamsize>(wat.size()));
		REQUIRE(out.good());
	}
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

} // namespace

TEST_CASE("Generated WasmJIT host thunks run ElvCore, EuphServices, HarukaAudio, LottePresentation, and WASI 0.1 together",
		  "[scripting][engine-bindings][wasm]")
{
	if (!haveWasmTools()) {
		WARN("wasm-tools not found; skipping live WasmJIT engine-bindings test");
		return;
	}

	TempDir saveDir("mh_eng_bind_saves");
	Euph::Io::SaveStorage saves(Euph::Io::SaveStorageConfig { saveDir.path.string() });

	// ElvCore setup.
	Elv::Util::LogBus logBus;
	Elv::Util::MemoryLogSink memLog;
	logBus.addSink(memLog);
	Elv::Util::RuntimeSettings settings;
	REQUIRE(settings.declare("sv_gravity", Elv::Util::SettingValue(800.0)));
	Elv::Input::InputMap inputMap;
	REQUIRE(inputMap.defineAction("jump", Elv::Input::InputActionKind::Button));
	inputMap.pushContext("gameplay");
	Mh::Scripting::Host::ElvCore::Context elvCtx { &logBus, &settings, &inputMap };
	Mh::Scripting::Host::ElvCore::setHost(elvCtx);

	// EuphServices setup.
	Euph::Loc::Localization loc;
	loc.insert("greet", "Hello");
	Euph::Conf::Configuration cfg;
	Mh::Scripting::Host::EuphServices::Context euphCtx { &loc, &cfg, &saves, "en" };
	Mh::Scripting::Host::EuphServices::setHost(euphCtx);

	// HarukaAudio setup.
	Hrk::Mixer mixer(Hrk::ChannelCount(2), Hrk::InterleavingType::INTERLEAVED,
					 Hrk::SampleRate(48000), Hrk::FrameCount(512));
	Hrk::SoundPlayer player(mixer);
	Hrk::AudioScene audioScene(8);
	Mh::Scripting::Host::HarukaAudio::Context audioCtx { nullptr, &mixer, &player, &audioScene, {} };
	Mh::Scripting::Host::HarukaAudio::setHost(audioCtx);

	// LottePresentation setup.
	Lotte::Scene::SceneGraph scene;
	Lotte::Gui::ScreenStack screens;
	screens.push(Lotte::Gui::ScreenEntry { .id = "hud" });
	Lotte::Gfx::DebugDrawBuffer debugDraw;
	Mh::Scripting::Host::LottePresentation::Context lotteCtx { &scene, &screens, nullptr, &debugDraw };
	Mh::Scripting::Host::LottePresentation::setHost(lotteCtx);

	// WASI 0.1 opt-in terminal sink.
	auto sink = std::make_shared<Mh::Scripting::Wasm::WasiBufferTerminalSink>();
	Mh::Scripting::Wasm::WasiConfig wasiCfg;
	wasiCfg.terminalSink = sink;
	Mh::Scripting::Wasm::WasiHost wasiHost(wasiCfg);

	Mh::Scripting::Wasm::NativeHandleTable handles;
	WASM::RegistryImportResolver resolver;
	wasiHost.attachPreview1(resolver);
	Mh::Scripting::Wasm::Generated::ElvCore::registerImports(resolver, &handles);
	Mh::Scripting::Wasm::Generated::EuphServices::registerImports(resolver, &handles);
	Mh::Scripting::Wasm::Generated::HarukaAudio::registerImports(resolver, &handles);
	Mh::Scripting::Wasm::Generated::LottePresentation::registerImports(resolver, &handles);

	const std::string_view wat = R"(
(module
  (import "wasi_snapshot_preview1" "fd_write" (func $fd_write (param i32 i32 i32 i32) (result i32)))
  (import "ElvCore" "logInfo" (func $logInfo (param i32 i32 i32 i32)))
  (import "ElvCore" "cvarSetNumber" (func $cvarSetNumber (param i32 i32 f64) (result i32)))
  (import "ElvCore" "cvarGetNumber" (func $cvarGetNumber (param i32 i32) (result f64)))
  (import "EuphServices" "locTranslate" (func $locTranslate (param i32 i32 i32 i32) (result i32)))
  (import "EuphServices" "saveWriteText" (func $saveWrite (param i32 i32 i32 i32) (result i32)))
  (import "EuphServices" "noiseSimplex2D" (func $noise (param i32 f32 f32) (result f32)))
  (import "HarukaAudio" "setMasterVolume" (func $setMasterVol (param f32)))
  (import "HarukaAudio" "SoundCue_create" (func $cueCreate (param i32 i32) (result i64)))
  (import "HarukaAudio" "SoundCue_set_volume" (func $cueSetVol (param i64 f32)))
  (import "HarukaAudio" "SoundCue_playAt" (func $cuePlayAt (param i64 i64 f32 f32 f32) (result i64)))
  (import "HarukaAudio" "SoundCue_dispose" (func $cueDispose (param i64) (result i32)))
  (import "LottePresentation" "SceneNode_create" (func $nodeCreate (param i32 i32) (result i64)))
  (import "LottePresentation" "SceneNode_setPosition" (func $nodeSetPos (param i64 f64 f64 f64)))
  (import "LottePresentation" "rootChildCount" (func $rootChildCount (result i32)))
  (import "LottePresentation" "drawDebugLine" (func $drawLine (param f32 f32 f32 f32 f32 f32 f32 f32 f32)))
  (memory (export "memory") 1)
  (data (i32.const 16) "wasm")
  (data (i32.const 32) "hello-from-wasm")
  (data (i32.const 64) "sv_gravity")
  (data (i32.const 80) "greet")
  (data (i32.const 96) "slot1")
  (data (i32.const 112) "sfx/boom.wav")
  (data (i32.const 128) "hero")
  (data (i32.const 144) "wasi-ok")
  (func (export "run_all") (result f64)
    (local $cue i64)
    (local $node i64)
    ;; WASI 0.1 stdout write -> verifies hostData did not collide with generated thunks.
    (i32.store (i32.const 0) (i32.const 144))
    (i32.store (i32.const 4) (i32.const 7))
    (drop (call $fd_write (i32.const 1) (i32.const 0) (i32.const 1) (i32.const 8)))
    ;; ElvCore log + cvar.
    (call $logInfo (i32.const 16) (i32.const 4) (i32.const 32) (i32.const 15))
    (drop (call $cvarSetNumber (i32.const 64) (i32.const 10) (f64.const 400.0)))
    ;; EuphServices loc + save + noise.
    (drop (call $locTranslate (i32.const 80) (i32.const 5) (i32.const 256) (i32.const 32)))
    (drop (call $saveWrite (i32.const 96) (i32.const 5) (i32.const 256) (i32.const 5)))
    (drop (call $noise (i32.const 7) (f32.const 0.5) (f32.const 0.25)))
    ;; HarukaAudio volume + handle-mode SoundCue lifecycle.
    (call $setMasterVol (f32.const 0.75))
    (local.set $cue (call $cueCreate (i32.const 112) (i32.const 12)))
    (call $cueSetVol (local.get $cue) (f32.const 0.5))
    (drop (call $cuePlayAt (local.get $cue) (i64.const 1) (f32.const 1.0) (f32.const 2.0) (f32.const 3.0)))
    (drop (call $cueDispose (local.get $cue)))
    ;; LottePresentation node + debug draw.
    (local.set $node (call $nodeCreate (i32.const 128) (i32.const 4)))
    (call $nodeSetPos (local.get $node) (f64.const 1.0) (f64.const 2.0) (f64.const 3.0))
    (call $drawLine (f32.const 0) (f32.const 0) (f32.const 0)
                    (f32.const 1) (f32.const 1) (f32.const 1)
                    (f32.const 1) (f32.const 0) (f32.const 0))
    (call $cvarGetNumber (i32.const 64) (i32.const 10))
  )
)
)";
	const auto wasm = assembleWat(wat, "mh_eng_bind_wat");
	auto runtime = WASM::Runtime::create("sljit");
	REQUIRE(runtime != nullptr);
	auto module = runtime->loadBytes(wasm);
	REQUIRE(module != nullptr);
	WASM::ModuleInstance& instance = runtime->instantiate(*module, resolver);
	instance.context()->hostData = wasiHost.preview1HostData();

	auto runAll = instance.exportedFunction("run_all");
	REQUIRE(runAll.has_value());
	const double gravity = WASM::callCallable<double>(*runAll);
	REQUIRE(gravity == Catch::Approx(400.0));
	REQUIRE(sink->stdoutString() == "wasi-ok");
	REQUIRE(memLog.records.size() == 1u);
	REQUIRE(memLog.records[0].category == "wasm");
	REQUIRE(memLog.records[0].message == "hello-from-wasm");
	REQUIRE(Mh::Scripting::Host::EuphServices::saveReadText("slot1") == "Hello");
	REQUIRE(player.masterVolume() == Catch::Approx(0.75f));
	REQUIRE(audioScene.voiceCount() == 1u);
	REQUIRE(scene.childCount() == 1u);
	REQUIRE(debugDraw.lineCount() > 0u);

	Mh::Scripting::Host::ElvCore::clearHost();
	Mh::Scripting::Host::EuphServices::clearHost();
	Mh::Scripting::Host::HarukaAudio::clearHost();
	Mh::Scripting::Host::LottePresentation::clearHost();
}

#ifdef MH_SCRIPTING_HAS_QUICKJS
TEST_CASE("Generated QuickJS bindings call ElvCore, EuphServices, HarukaAudio, and LottePresentation",
		  "[scripting][engine-bindings][quickjs]")
{
	TempDir saveDir("mh_eng_bind_qjs_saves");
	Euph::Io::SaveStorage saves(Euph::Io::SaveStorageConfig { saveDir.path.string() });

	Elv::Util::LogBus logBus;
	Elv::Util::MemoryLogSink memLog;
	logBus.addSink(memLog);
	Elv::Util::RuntimeSettings settings;
	REQUIRE(settings.declare("r_fov", Elv::Util::SettingValue(90.0)));
	Elv::Input::InputMap inputMap;
	inputMap.pushContext("menu");
	Mh::Scripting::Host::ElvCore::Context elvCtx { &logBus, &settings, &inputMap };
	Mh::Scripting::Host::ElvCore::setHost(elvCtx);

	Euph::Loc::Localization loc;
	loc.insert("title", "MhLib");
	Euph::Conf::Configuration cfg;
	Mh::Scripting::Host::EuphServices::Context euphCtx { &loc, &cfg, &saves, "en" };
	Mh::Scripting::Host::EuphServices::setHost(euphCtx);

	Hrk::Mixer mixer(Hrk::ChannelCount(2), Hrk::InterleavingType::INTERLEAVED,
					 Hrk::SampleRate(48000), Hrk::FrameCount(512));
	Hrk::SoundPlayer player(mixer);
	Hrk::AudioScene audioScene(8);
	Mh::Scripting::Host::HarukaAudio::Context audioCtx { nullptr, &mixer, &player, &audioScene, {} };
	Mh::Scripting::Host::HarukaAudio::setHost(audioCtx);

	Lotte::Scene::SceneGraph scene;
	Lotte::Gui::ScreenStack screens;
	screens.push(Lotte::Gui::ScreenEntry { .id = "main_menu" });
	Lotte::Gfx::DebugDrawBuffer debugDraw;
	Mh::Scripting::Host::LottePresentation::Context lotteCtx { &scene, &screens, nullptr, &debugDraw };
	Mh::Scripting::Host::LottePresentation::setHost(lotteCtx);

	DummyIo io;
	io.mainScript = R"(
import * as ElvCore from 'ElvCore';
import * as EuphServices from 'EuphServices';
import * as HarukaAudio from 'HarukaAudio';
import * as LottePresentation from 'LottePresentation';

ElvCore.logInfo('qjs', EuphServices.locTranslate('title'));
ElvCore.cvarSetNumber('r_fov', 105);
EuphServices.cfgSetInt('graphics', 'iWidth', 1920);
EuphServices.saveWriteText('qjs_slot', ElvCore.inputActiveContext());
HarukaAudio.setMasterVolume(0.4);
const cue = new HarukaAudio.SoundCue('sfx/click.wav');
cue.volume = 0.8;
cue.playAt(42, 0, 1, 2);
cue.dispose();
const node = new LottePresentation.SceneNode('camera_rig');
node.setPosition(3, 4, 5);
node.dispose();
LottePresentation.drawDebugLine(0, 0, 0, 2, 2, 2, 0, 1, 0);
)";
	JS::Core js(io);
	js.insertRawModule("ElvCore", [](JSContext* cx, JSValueConst m) {
		(void)Mh::Scripting::Generated::ElvCore::registerElvCoreQuickJsModule(cx, m);
	});
	js.insertRawModule("EuphServices", [](JSContext* cx, JSValueConst m) {
		(void)Mh::Scripting::Generated::EuphServices::registerEuphServicesQuickJsModule(cx, m);
	});
	js.insertRawModule("HarukaAudio", [](JSContext* cx, JSValueConst m) {
		(void)Mh::Scripting::Generated::HarukaAudio::registerHarukaAudioQuickJsModule(cx, m);
	});
	js.insertRawModule("LottePresentation", [](JSContext* cx, JSValueConst m) {
		(void)Mh::Scripting::Generated::LottePresentation::registerLottePresentationQuickJsModule(cx, m);
	});
	REQUIRE_NOTHROW(js.run(JS::ModuleFormat::ESModules));
	REQUIRE(memLog.records.size() == 1u);
	REQUIRE(memLog.records[0].message == "MhLib");
	REQUIRE(settings.getFloat("r_fov") == Catch::Approx(105.0));
	REQUIRE(cfg.getSections()["graphics"].getInteger("iWidth", 0) == 1920);
	REQUIRE(Mh::Scripting::Host::EuphServices::saveReadText("qjs_slot") == "menu");
	REQUIRE(player.masterVolume() == Catch::Approx(0.4f));
	REQUIRE(audioScene.voiceCount() == 1u);
	REQUIRE(scene.childCount() == 1u);
	REQUIRE(debugDraw.lineCount() > 0u);

	js.releaseNativeObjects();
	Mh::Scripting::Host::ElvCore::clearHost();
	Mh::Scripting::Host::EuphServices::clearHost();
	Mh::Scripting::Host::HarukaAudio::clearHost();
	Mh::Scripting::Host::LottePresentation::clearHost();
}
#endif
