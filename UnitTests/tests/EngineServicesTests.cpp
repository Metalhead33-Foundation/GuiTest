/**
 * @file EngineServicesTests.cpp
 * @brief Engine service and GPU producer tests: runtime settings, logging, input mapping,
 *        replication policy, animation/audio metadata and render passes.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Elvavena/Input/ElvInputMapping.hpp>
#include <Elvavena/Net/ElvNetReplicationPolicy.hpp>
#include <Elvavena/Util/Runtime/ElvLogging.hpp>
#include <Elvavena/Util/Runtime/ElvSettings.hpp>
#include <Euphemy/Io/EuphMemoryDevice.hpp>
#include <Haruka/Advanced/HrAudioScene.hpp>
#include <Haruka/IO/HrkWaveMetadata.hpp>
#include <Lotte/Asset/LteAnimationMetadata.hpp>
#include <Lotte/GFX/LteBezier.hpp>
#include <Lotte/GFX/LteCamera.hpp>
#include <Lotte/GFX/LteDecalMeshPass.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Lotte/GFX/LteForwardPass.hpp>
#include <Lotte/GFX/LteHiZTrace.hpp>
#include <Lotte/GFX/LtePostChain.hpp>
#include <Lotte/GFX/LteMeshFormat.hpp>
#include <Lotte/GFX/LteOcclusion.hpp>
#include <Lotte/GFX/LtePortalConsumer.hpp>
#include <Lotte/GFX/LteReflection.hpp>
#include <Lotte/GFX/LteTessellationPass.hpp>
#include <Lotte/Material/LteMaterialModel.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

namespace {

std::vector<Kld::GfxOp> writeOps(Lotte::CommandBuffer& commands)
{
	std::vector<Kld::GfxOp> ops;
	commands.getCommandBuffer().onWriteBuffer(
[&ops](const auto& vec) { ops.assign(vec.begin(), vec.end()); });
	return ops;
}

std::size_t countOps(const std::vector<Kld::GfxOp>& ops, Kld::Opcode opcode)
{
	return static_cast<std::size_t>(std::count_if(ops.begin(), ops.end(),
		[opcode](const Kld::GfxOp& op) { return op.opcode == opcode; }));
}

void dummyReadback(const void*, std::uint32_t, void*) {}

} // namespace

TEST_CASE("Runtime settings enforce flags, latching, archive and overrides",
  "[runtime][settings]")
{
	using namespace Elv::Util;
	SettingFlags flags = 0;
	REQUIRE(parseSettingFlags("archive | latch", flags));
	CHECK(hasSettingFlag(flags, SettingFlag::Archive));
	CHECK(hasSettingFlag(flags, SettingFlag::Latch));
	CHECK(parseSettingFlags("bogus", flags) == false);
	CHECK(settingFlagNames(settingFlag(SettingFlag::Cheat)).size() == 1u);
	RuntimeSettings settings;
	REQUIRE(settings.declare("r_shadows", true, settingFlag(SettingFlag::Archive)));
	REQUIRE(settings.declare("ui_scale", 1.0, settingFlag(SettingFlag::ReadOnly)));
	REQUIRE(settings.declare("r_cheat", false,
settingFlag(SettingFlag::Cheat) | settingFlag(SettingFlag::Archive)));
	REQUIRE(settings.declare("r_mode", std::int64_t { 0 },
settingFlag(SettingFlag::Latch) | settingFlag(SettingFlag::Archive)));
	CHECK_FALSE(settings.declare("r_shadows", false));
	CHECK(settings.getBool("r_shadows") == true);
	CHECK(settings.set("ui_scale", 2.0) == SetResult::ReadOnly);
	CHECK(settings.set("r_cheat", true) == SetResult::CheatBlocked);
	settings.setCheatsEnabled(true);
	CHECK(settings.set("r_cheat", true) == SetResult::Ok);
	CHECK(settings.setFromString("r_shadows", "false") == SetResult::Ok);
	CHECK(settings.setFromString("r_shadows", "maybe") == SetResult::InvalidValue);
	CHECK(settings.set("r_mode", std::int64_t { 3 }) == SetResult::LatchedPending);
	CHECK(settings.getInt("r_mode") == 0);
	CHECK(settings.applyLatched() == 1u);
	CHECK(settings.getInt("r_mode") == 3);
	CHECK(settings.complete("r_").size() == 3u);
	const std::string archive = settings.saveArchive();
	CHECK(archive.find("ui_scale") == std::string::npos);
	CHECK(archive.find("r_cheat \"true\"") != std::string::npos);
	CHECK(archive.find("r_shadows \"false\"") != std::string::npos);
	RuntimeSettings loaded;
	REQUIRE(loaded.declare("r_shadows", true, settingFlag(SettingFlag::Archive)));
	REQUIRE(loaded.declare("r_mode", std::int64_t { 0 },
settingFlag(SettingFlag::Latch) | settingFlag(SettingFlag::Archive)));
	loaded.setCheatsEnabled(true);
	size_t applied = 0;
	CHECK(loaded.loadArchive("r_shadows \"false\"\n# comment\nr_mode 5\n", &applied));
	CHECK(applied == 2u);
	CHECK(loaded.getBool("r_shadows") == false);
	loaded.applyLatched();
	CHECK(loaded.getInt("r_mode") == 5);
	const std::array<std::string_view, 2> arguments { "--r_shadows=true", "--r_mode=7" };
	CHECK(loaded.applyCommandLine(arguments) == 2u);
	CHECK(loaded.getBool("r_shadows") == true);
	CHECK_FALSE(loaded.loadArchive("malformed"));
}

TEST_CASE("Console executes built-ins and registered commands on quoted lines",
  "[runtime][console]")
{
	using namespace Elv::Util;
	RuntimeSettings settings;
	REQUIRE(settings.declare("r_shadows", true, settingFlag(SettingFlag::Archive), "shadow toggle"));
	Console console(&settings);
	std::vector<std::string> lines;
	const auto output = [&lines](std::string_view line) { lines.emplace_back(line); };
	CHECK(console.execute("set r_shadows false", output));
	REQUIRE(lines.size() == 1u);
	CHECK(lines.back() == "r_shadows = false");
	CHECK_FALSE(settings.getBool("r_shadows"));
	CHECK(console.execute("get r_shadows", output));
	CHECK(lines.back() == "r_shadows = false");
	CHECK_FALSE(console.execute("set nope 1", output));
	CHECK_FALSE(console.execute("nope", output));
	CHECK(console.execute("  # comment", output));
	CHECK(console.registerCommand("echo", "echo <text>",
[](std::span<const std::string_view> args, const std::function<void(std::string_view)>& out) {
			std::string joined;
			for (std::string_view arg : args) {
				if (!joined.empty())
					joined.push_back(' ');
				joined += std::string(arg);
			}
			out(joined);
			return true;
		}));
	CHECK(console.execute("echo \"hello world\"", output));
	CHECK(lines.back() == "hello world");
	CHECK(console.commands() == std::vector<std::string> { "echo" });
	CHECK(console.complete("ec") == std::vector<std::string> { "echo" });
	CHECK(console.execute("help r_shadows", output));
	CHECK(lines.back() == "r_shadows (bool): shadow toggle");
}

TEST_CASE("Log bus filters per sink and progress reports its lifecycle", "[log][sinks][progress]")
{
	using namespace Elv::Util;
	LogBus bus;
	MemoryLogSink all;
	MemoryLogSink warnings;
	MemoryLogSink network;
	std::uint64_t callbackCount = 0;
	CallbackLogSink callback([&callbackCount](const LogRecord&) { ++callbackCount; });
	bus.addSink(all);
	bus.addSink(warnings, LogSeverity::Warning);
	bus.addSink(network, LogSeverity::Trace, "net");
	bus.addSink(callback);
	bus.log(LogSeverity::Info, "net", "info");
	bus.log(LogSeverity::Warning, "net", "warn");
	bus.log(LogSeverity::Error, "render", "error");
	CHECK(all.records.size() == 3u);
	CHECK(warnings.records.size() == 2u);
	CHECK(network.records.size() == 2u);
	CHECK(callbackCount == 3u);
	CHECK(all.records[0].sequence == 1u);
	CHECK(all.records[1].sequence == 2u);
	CHECK(bus.recordCount() == 3u);
	bus.setMinimum(LogSeverity::Warning);
	bus.log(LogSeverity::Info, "net", "dropped");
	bus.log(LogSeverity::Info, "net", "dropped");
	CHECK(all.records.size() == 3u);
	bus.log(LogSeverity::Warning, "render", "kept");
	CHECK(all.records.size() == 4u);
	CHECK(warnings.count(LogSeverity::Warning) == 2u);
	CHECK(network.count("net") >= 1u);
	CHECK(bus.removeSink(network));
	CHECK_FALSE(bus.removeSink(network));
	LogSeverity parsed = LogSeverity::Info;
	CHECK(parseLogSeverity("warning", parsed));
	CHECK(parsed == LogSeverity::Warning);
	CHECK(logSeverityName(parsed) == "warning");

	LogBus progressBus;
	MemoryLogSink progressSink;
	progressBus.addSink(progressSink, LogSeverity::Debug, "progress");
	ProgressReporter reporter(&progressBus);
	reporter.begin("load", 4u);
	CHECK(reporter.isActive());
	reporter.update(1u, "step");
	CHECK(reporter.state().step == 1u);
	CHECK(reporter.end("ok"));
	CHECK_FALSE(reporter.end());
	CHECK(progressSink.records.size() == 3u);
	CHECK(progressSink.records.front().message.find("begin load 4") != std::string::npos);
	reporter.begin("cancel", 2u);
	reporter.requestCancel();
	CHECK_FALSE(reporter.end());
	CHECK(reporter.isCancelled());
	CHECK(progressSink.records.back().severity == LogSeverity::Warning);
}

TEST_CASE("Subsystem hooks route subsystem.verb lines to handlers", "[log][hooks]")
{
	using namespace Elv::Util;
	SubsystemCommands commands;
	std::string received;
	REQUIRE(commands.registerSubsystem("render",
[&received](std::span<const std::string_view> args, const CommandOutput& output) {
			for (std::string_view arg : args)
				received += std::string(arg) + ";";
			if (output)
				output("ok");
			return true;
		}));
	CHECK_FALSE(commands.registerSubsystem("bad.name", [](auto, const auto&) { return true; }));
	std::vector<std::string> lines;
	CHECK(commands.execute("render.stats 2 3",
[&lines](std::string_view line) { lines.emplace_back(line); }));
	CHECK(received == "2;3;");
	CHECK(lines == std::vector<std::string> { "ok" });
	CHECK_FALSE(commands.execute("audio.play"));
	CHECK(commands.names() == std::vector<std::string> { "render" });
	CHECK(commands.complete("re") == std::vector<std::string> { "render" });
	CHECK(commands.unregisterSubsystem("render"));
	LogBus bus;
	MemoryLogSink sink;
	bus.addSink(sink, LogSeverity::Trace, "console");
	logOutput(bus, LogSeverity::Info)("hello");
	REQUIRE(sink.records.size() == 1u);
	CHECK(sink.records.front().message == "hello");
}

TEST_CASE("Replication roles gate RPCs and the scheduler starves fairly",
  "[net][roles][budget]")
{
	using namespace Elv;
	using namespace Elv::Net;
	ReplicationRole role = ReplicationRole::None;
	CHECK(parseReplicationRole("autonomousproxy", role));
	CHECK(role == ReplicationRole::AutonomousProxy);
	CHECK(replicationRoleName(role) == "autonomousproxy");
	const NetId serverEntity = NetId::fromParts(1u, 1u);
	const NetId clientEntity = NetId::fromParts(2u, 1u);
	RoleTable roles;
	roles.assign(serverEntity, ReplicationRole::Authority, ReplicationRole::SimulatedProxy);
	roles.assign(clientEntity, ReplicationRole::AutonomousProxy, ReplicationRole::Authority, 7u);
	CHECK(roles.isAuthority(serverEntity));
	CHECK(roles.size() == 2u);
	CHECK(roles.maySendRpc(serverEntity, RpcTarget::Multicast, 1u, true));
	CHECK_FALSE(roles.maySendRpc(serverEntity, RpcTarget::Multicast, 1u, false));
	CHECK(roles.maySendRpc(clientEntity, RpcTarget::Server, 7u, false));
	CHECK_FALSE(roles.maySendRpc(clientEntity, RpcTarget::Others, 7u, false));
	CHECK_FALSE(roles.maySendRpc(clientEntity, RpcTarget::Server, 8u, false));
	CHECK_FALSE(roles.maySendRpc(NetId::fromParts(9u, 1u), RpcTarget::Server, 7u, true));

	ReplicationScheduler scheduler(100);
	const NetId a = NetId::fromParts(10u, 1u);
	const NetId b = NetId::fromParts(11u, 1u);
	const NetId spawned = NetId::fromParts(12u, 1u);
	ReplicaCandidate candidateA { a, 1.0f, 60, false, false };
	ReplicaCandidate candidateB { b, 1.0f, 50, false, false };
	const std::array<ReplicaCandidate, 2> tie { candidateA, candidateB };
	const ScheduleResult first = scheduler.schedule(tie);
	CHECK(first.scheduled == std::vector<NetId> { a });
	CHECK(first.starved == std::vector<NetId> { b });
	CHECK(scheduler.starvation(b) == 1u);
	const ScheduleResult second = scheduler.schedule(tie);
	CHECK(second.scheduled == std::vector<NetId> { b });
	CHECK(second.starved == std::vector<NetId> { a });
	CHECK(scheduler.starvation(a) == 1u);
	CHECK(scheduler.starvation(b) == 0u);
	ReplicationScheduler spawnScheduler(80);
	const std::array<ReplicaCandidate, 2> spawnTie {
		ReplicaCandidate { a, 10.0f, 60, false, false },
		ReplicaCandidate { spawned, 0.0f, 40, true, true } };
	const ScheduleResult spawnResult = spawnScheduler.schedule(spawnTie);
	REQUIRE(spawnResult.scheduled.size() == 1u);
	CHECK(spawnResult.scheduled[0] == spawned);
	CHECK(spawnResult.bytesUsed == 40u);
	CHECK(spawnResult.starved == std::vector<NetId> { a });
}

TEST_CASE("Bunch coalescing keeps order and rejects oversize updates", "[net][coalesce]")
{
	using namespace Elv;
	using namespace Elv::Net;
	BunchCoalescer coalescer(10);
	const NetId a = NetId::fromParts(1u, 1u);
	const NetId b = NetId::fromParts(2u, 1u);
	const NetId c = NetId::fromParts(3u, 1u);
	const NetId d = NetId::fromParts(4u, 1u);
	CHECK(coalescer.push(ReplicationUpdate { a, true, std::vector<std::byte>(4) }));
	CHECK(coalescer.push(ReplicationUpdate { b, true, std::vector<std::byte>(4) }));
	CHECK(coalescer.push(ReplicationUpdate { c, false, std::vector<std::byte>(3) }));
	CHECK(coalescer.push(ReplicationUpdate { d, true, std::vector<std::byte>(4) }));
	CHECK(coalescer.pendingCount() == 4u);
	CHECK(coalescer.pendingBytes() == 15u);
	CHECK_FALSE(coalescer.push(ReplicationUpdate { a, true, std::vector<std::byte>(11) }));
	const std::vector<Bunch> bunches = coalescer.pack();
	REQUIRE(bunches.size() == 3);
	CHECK(bunches[0].reliable);
	CHECK(bunches[0].entities == std::vector<NetId> { a, b });
	CHECK(bunches[0].bytes.size() == 8u);
	CHECK_FALSE(bunches[1].reliable);
	CHECK(bunches[1].entities == std::vector<NetId> { c });
	CHECK(bunches[2].reliable);
	CHECK(bunches[2].entities == std::vector<NetId> { d });
	CHECK(coalescer.pendingCount() == 0u);
	CHECK(coalescer.pendingBytes() == 0u);
}

TEST_CASE("Animation notifies fire across intervals and loop wraps", "[asset][anim]")
{
	using namespace Lotte::Asset;
	AnimationClipMetadata clip;
	clip.clipName = "walk";
	clip.durationSeconds = 1.0f;
	clip.notifies = { { "step", 0.25f }, { "jump", 0.5f }, { "land", 0.0f } };
	const std::vector<FiredNotify> fired = advanceAnimationNotifies(0.1f, 0.6f, clip, false);
	REQUIRE(fired.size() == 2u);
	CHECK(fired[0].name == "step");
	CHECK(fired[1].name == "jump");
	const std::vector<FiredNotify> wrap = advanceAnimationNotifies(0.6f, 0.1f, clip, true);
	REQUIRE(wrap.size() == 1u);
	CHECK(wrap[0].name == "land");
	CHECK(advanceAnimationNotifies(0.5f, 0.5f, clip, false).empty());
	const std::vector<FiredNotify> exclusive = advanceAnimationNotifies(0.25f, 0.5f, clip, false);
	REQUIRE(exclusive.size() == 1u);
	CHECK(exclusive[0].name == "jump");
	const std::vector<FiredNotify> inclusive = advanceAnimationNotifies(0.0f, 0.25f, clip, false);
	REQUIRE(inclusive.size() == 1u);
	CHECK(inclusive[0].name == "step");
	CHECK(advanceAnimationNotifies(0.6f, 0.1f, clip, false).empty());
	AnimationClipMetadata empty;
	CHECK(advanceAnimationNotifies(0.0f, 1.0f, empty, false).empty());
}

TEST_CASE("Mesh metadata selects LODs and finds attachment tags", "[asset][metadata]")
{
	using namespace Lotte::Asset;
	MeshMetadata metadata;
	metadata.name = "crate";
	metadata.lods = { { 0u, "crate_hi", 10.0f }, { 1u, "crate_lo", 50.0f } };
	MeshTag tag;
	tag.name = "lid";
	tag.position = glm::vec3(1.0f, 2.0f, 3.0f);
	metadata.tags = { tag };
	CHECK(selectMeshLod(metadata, 5.0f) == 0u);
	CHECK(selectMeshLod(metadata, 10.0f) == 0u);
	CHECK(selectMeshLod(metadata, 20.0f) == 1u);
	CHECK(selectMeshLod(metadata, 500.0f) == 1u);
	MeshMetadata empty;
	CHECK(selectMeshLod(empty, 1.0f) == 0u);
	const MeshTag* found = findMeshTag(metadata, "lid");
	REQUIRE(found != nullptr);
	CHECK(found->position == glm::vec3(1.0f, 2.0f, 3.0f));
	CHECK(findMeshTag(metadata, "missing") == nullptr);
	const glm::mat4 transform = meshTagTransform(tag);
	CHECK(glm::vec3(transform[3]) == glm::vec3(1.0f, 2.0f, 3.0f));
	CHECK(glm::length(glm::normalize(glm::vec3(transform[2])) - glm::vec3(0.0f, 0.0f, 1.0f))
< 1e-4f);
}

TEST_CASE("Audio scene attenuates and pans voices around the listener", "[audio][listener]")
{
	using namespace Hrk;
	AudioScene scene;
	ListenerPose pose;
	pose.position = glm::vec3 { 0.0f, 0.0f, 0.0f };
	pose.forward = glm::vec3 { 0.0f, 0.0f, -1.0f };
	pose.up = glm::vec3 { 0.0f, 1.0f, 0.0f };
	scene.setListener(pose);
	VoiceParameters params;
	params.gain = 1.0f;
	params.radius = 10.0f;
	const std::uint64_t right = scene.playActorVoice(1u, 1u, glm::vec3 { 5.0f, 0.0f, 0.0f }, params);
	REQUIRE(right != 0u);
	CHECK(scene.gainOf(right) == Catch::Approx(0.5f));
	CHECK(scene.panOf(right) == Catch::Approx(1.0f));
	const std::uint64_t left = scene.playActorVoice(2u, 1u, glm::vec3 { -5.0f, 0.0f, 0.0f }, params);
	CHECK(scene.panOf(left) == Catch::Approx(-1.0f));
	CHECK(scene.gainOf(left) == Catch::Approx(0.5f));
	CHECK(scene.moveActor(1u, glm::vec3 { 0.0f, 0.0f, 0.0f }));
	CHECK(scene.gainOf(right) == Catch::Approx(1.0f));
	CHECK(scene.panOf(right) == Catch::Approx(0.0f));
	CHECK_FALSE(scene.moveActor(99u, glm::vec3 {}));
	CHECK(scene.stopActor(1u) == 1u);
	CHECK(scene.noteActorDestroyed(2u) == 1u);
	CHECK(scene.voiceCount() == 0u);
	CHECK(scene.gainOf(right) == 0.0f);
}

TEST_CASE("Audio scene bounds and steals actor voices", "[audio][voices]")
{
	using namespace Hrk;
	AudioScene tiny(1);
	VoiceParameters quiet;
	quiet.priority = 0.0f;
	VoiceParameters loud;
	loud.priority = 5.0f;
	CHECK(tiny.playActorVoice(0u, 1u, glm::vec3 {}) == 0u);
	CHECK(tiny.playActorVoice(1u, 0u, glm::vec3 {}) == 0u);
	const std::uint64_t first = tiny.playActorVoice(1u, 1u, glm::vec3 {}, quiet);
	REQUIRE(first != 0u);
	const std::uint64_t second = tiny.playActorVoice(2u, 2u, glm::vec3 {}, loud);
	REQUIRE(second != 0u);
	CHECK(tiny.voiceCount() == 1u);
	CHECK(tiny.voices().front().actor == 2u);
	CHECK(second > first);
	tiny.setMaxVoices(0u);
	CHECK(tiny.voiceCount() == 0u);
	CHECK(tiny.playActorVoice(3u, 3u, glm::vec3 {}) == 0u);
	AudioScene zero(0);
	CHECK(zero.playActorVoice(1u, 1u, glm::vec3 {}) == 0u);
	AudioScene scene;
	VoiceParameters silent = quiet;
	silent.radius = 0.0f;
	const std::uint64_t s = scene.playActorVoice(5u, 1u, glm::vec3 { 1.0f, 0.0f, 0.0f }, silent);
	CHECK(scene.gainOf(s) == 0.0f);
	VoiceParameters far = quiet;
	far.radius = 1.0f;
	const std::uint64_t f = scene.playActorVoice(6u, 1u, glm::vec3 { 5.0f, 0.0f, 0.0f }, far);
	CHECK(scene.gainOf(f) == 0.0f);
}

TEST_CASE("Wave smpl chunks expose loop points and wrap frame positions", "[audio][wave]")
{
	using namespace Hrk;
	std::vector<std::byte> bytes(12 + 8 + 60, std::byte { 0 });
	auto putTag = [&bytes](std::size_t offset, const char* tag) {
		for (std::size_t i = 0; i < 4; ++i)
			bytes[offset + i] = static_cast<std::byte>(tag[i]);
	};
	auto putLe = [&bytes](std::size_t offset, std::uint32_t value) {
		for (std::size_t i = 0; i < 4; ++i)
			bytes[offset + i] = static_cast<std::byte>((value >> (8 * i)) & 0xFFu);
	};
	putTag(0, "RIFF");
	putLe(4, static_cast<std::uint32_t>(bytes.size() - 8));
	putTag(8, "WAVE");
	putTag(12, "smpl");
	putLe(16, 60);
	putLe(20 + 28, 1);
	putLe(20 + 36 + 8, 100);
	putLe(20 + 36 + 12, 199);
	putLe(20 + 36 + 20, 0);
	const WaveLoopInfo loop = parseWaveLoopInfo(bytes);
	REQUIRE(loop.valid);
	CHECK(loop.loopStart == 100u);
	CHECK(loop.loopEnd == 200u);
	CHECK(loop.loopCount == 0u);
	CHECK(waveFrameAfterLoop(loop, 150, 1000) == 150u);
	CHECK(waveFrameAfterLoop(loop, 250, 1000) == 150u);
	CHECK(waveFrameAfterLoop(loop, 200, 1000) == 100u);
	CHECK(waveFrameAfterLoop(loop, 160, 150) == 110u);
	WaveLoopInfo invalid;
	CHECK(waveFrameAfterLoop(invalid, 250, 1000) == 250u);
	const std::vector<std::byte> notRiff(16, std::byte { 0 });
	CHECK_FALSE(parseWaveLoopInfo(notRiff).valid);
	CHECK_FALSE(parseWaveLoopInfo(bytes).loopEnd == 0u);
}

TEST_CASE("Input map tracks contexts, actions, axes and thresholds", "[input][mapping]")
{
	using namespace Elv::Input;
	InputMap map;
	REQUIRE(map.defineAction("jump", InputActionKind::Button));
	REQUIRE(map.defineAction("move", InputActionKind::Axis));
	REQUIRE(map.defineAction("fire", InputActionKind::Button));
	REQUIRE(map.defineAction("scroll", InputActionKind::Axis));
	CHECK_FALSE(map.defineAction("jump", InputActionKind::Button));
	CHECK(map.bind("game", "jump", InputBinding { InputDevice::Key, 32, 1.0f }));
	CHECK(map.bind("game", "move", InputBinding { InputDevice::GamepadAxis, 0, 1.0f }));
	CHECK(map.bind("game", "move", InputBinding { InputDevice::Key, 68, -1.0f }));
	CHECK_FALSE(map.bind("game", "missing", InputBinding { InputDevice::Key, 1, 1.0f }));
	CHECK_FALSE(map.bind("game", "jump", InputBinding { InputDevice::Key, 32, 1.0f }));
	map.apply(InputEvent { InputDevice::Key, 32, 1.0f });
	CHECK_FALSE(map.state("jump")->pressed);
	map.pushContext("game");
	map.apply(InputEvent { InputDevice::Key, 32, 1.0f });
	CHECK(map.state("jump")->pressed);
	CHECK(map.state("jump")->justPressed);
	CHECK(map.state("jump")->value == 1.0f);
	map.apply(InputEvent { InputDevice::Key, 32, 1.0f });
	CHECK_FALSE(map.state("jump")->justPressed);
	map.apply(InputEvent { InputDevice::Key, 32, 0.0f });
	CHECK(map.state("jump")->justReleased);
	map.apply(InputEvent { InputDevice::GamepadAxis, 0, 0.5f });
	CHECK(map.state("move")->value == Catch::Approx(0.5f));
	CHECK(map.state("move")->pressed);
	map.apply(InputEvent { InputDevice::Key, 68, 1.0f });
	CHECK(map.state("move")->value == Catch::Approx(-0.5f));
	map.popContext();
	map.apply(InputEvent { InputDevice::Key, 68, 0.0f });
	CHECK(map.state("move")->value == Catch::Approx(0.0f));

	map.pushContext("game");
	map.setThresholds(0.5f, 0.3f);
	map.apply(InputEvent { InputDevice::Key, 32, 1.0f });
	map.tick(0.3f);
	CHECK_FALSE(map.state("jump")->holdTriggered);
	map.tick(0.3f);
	CHECK(map.state("jump")->holdTriggered);
	map.tick(0.1f);
	CHECK_FALSE(map.state("jump")->holdTriggered);
	map.apply(InputEvent { InputDevice::Key, 32, 0.0f });
	map.tick(0.1f);
	map.apply(InputEvent { InputDevice::Key, 32, 1.0f });
	map.apply(InputEvent { InputDevice::Key, 32, 0.0f });
	map.tick(0.1f);
	map.apply(InputEvent { InputDevice::Key, 32, 1.0f });
	CHECK(map.state("jump")->doubleTap);

	REQUIRE(map.bind("menu", "scroll", InputBinding { InputDevice::MouseWheel, 0, 1.0f }));
	map.pushContext("menu");
	map.apply(InputEvent { InputDevice::MouseWheel, 0, 2.0f });
	CHECK(map.state("scroll")->value == Catch::Approx(2.0f));
	map.apply(InputEvent { InputDevice::Key, 999, 0.0f });
	CHECK(map.state("scroll")->value == Catch::Approx(0.0f));

	REQUIRE(map.bind("game", "fire", InputBinding { InputDevice::Key, 32, 1.0f }));
	const std::vector<std::string> conflicts = map.conflicts();
	REQUIRE(conflicts.size() == 1u);
	CHECK(conflicts.front() == "game key:32 -> fire,jump");
	const std::string text = map.serialize();
	InputMap restored;
	REQUIRE(restored.defineAction("jump", InputActionKind::Button));
	REQUIRE(restored.defineAction("move", InputActionKind::Axis));
	REQUIRE(restored.defineAction("fire", InputActionKind::Button));
	REQUIRE(restored.defineAction("scroll", InputActionKind::Axis));
	REQUIRE(restored.deserialize(text));
	CHECK(restored.bindingCount() == map.bindingCount());
	CHECK(restored.serialize() == text);
	CHECK_FALSE(restored.deserialize("game jump key 32 1 extra"));
	CHECK_FALSE(restored.deserialize("game missing key 32 1"));
	CHECK(restored.unbind("game", "jump", InputBinding { InputDevice::Key, 32, 1.0f }));
	CHECK_FALSE(restored.unbind("game", "jump", InputBinding { InputDevice::Key, 32, 1.0f }));
}

TEST_CASE("Mesh-decals draw one indexed batch per material with the mesh shaders",
  "[decals][mesh]")
{
	using namespace Lotte;
	using namespace Lotte::Gfx;
	CommandBuffer commands;
	ResourceFactory factory(commands);
	DecalMeshPass pass = DecalMeshPass::create(factory);
	REQUIRE(pass.isValid());
	REQUIRE_NOTHROW(embeddedShader("decal_mesh.vert"));
	REQUIRE_NOTHROW(embeddedShader("decal_mesh.frag"));
	DecalBatch batch;
	batch.material = "stone";
	DecalTriangle triangle;
	triangle.a = glm::vec3(0.0f);
	triangle.b = glm::vec3(1.0f, 0.0f, 0.0f);
	triangle.c = glm::vec3(0.0f, 0.0f, 1.0f);
	triangle.uvB = glm::vec2(1.0f, 0.0f);
	triangle.uvC = glm::vec2(0.0f, 1.0f);
	batch.triangles.push_back(triangle);
	DecalBatch empty;
	const std::array<DecalBatch, 2> batches { batch, empty };
	CHECK(pass.record(commands, glm::mat4(1.0f), batches, 7u, 0.5f) == 1u);
	std::vector<Kld::GfxOp> ops = writeOps(commands);
	CHECK(countOps(ops, Kld::Opcode::BindPipeline) == 1u);
	CHECK(countOps(ops, Kld::Opcode::BindVertexBuffer) == 1u);
	CHECK(countOps(ops, Kld::Opcode::BindIndexBuffer) == 1u);
	CHECK(countOps(ops, Kld::Opcode::BindTexture) == 1u);
	CHECK(countOps(ops, Kld::Opcode::DrawIndexedTriangles) == 1u);
	CHECK(pass.record(commands, glm::mat4(1.0f), std::span<const DecalBatch>(&empty, 1), 7u, 0.5f) == 0u);
	ops = writeOps(commands);
	CHECK(countOps(ops, Kld::Opcode::DrawIndexedTriangles) == 1u);
}

TEST_CASE("A skinned mesh-decal pass draws with the joint palette it is given",
  "[decals][mesh][skin]")
{
	using namespace Lotte;
	using namespace Lotte::Gfx;
	CommandBuffer commands;
	ResourceFactory factory(commands);
	DecalMeshPass pass = DecalMeshPass::createSkinned(factory);
	REQUIRE(pass.isValid());
	REQUIRE(pass.isSkinnedValid());
	CHECK(pass.paletteForm() == SkinPaletteForm::Matrix);
	CHECK(pass.paletteBinding() == SkinPaletteBinding::StorageBuffer);
	// The four palette permutations are embedded, like the forward pass's own skinned stages.
	REQUIRE_NOTHROW(embeddedShader("decal_mesh_skinned.vert"));
	REQUIRE_NOTHROW(embeddedShader("decal_mesh_skinned_tex.vert"));
	REQUIRE_NOTHROW(embeddedShader("decal_mesh_skinned_dq.vert"));
	REQUIRE_NOTHROW(embeddedShader("decal_mesh_skinned_dq_tex.vert"));

	DecalBatch batch;
	batch.material = "stone";
	DecalTriangle triangle;
	triangle.a = glm::vec3(0.0f);
	triangle.b = glm::vec3(1.0f, 0.0f, 0.0f);
	triangle.c = glm::vec3(0.0f, 0.0f, 1.0f);
	triangle.skin[0] = DecalSkin { glm::uvec4(1u, 0u, 0u, 0u), glm::vec4(1.0f, 0.0f, 0.0f, 0.0f) };
	batch.triangles.push_back(triangle);
	const std::array<DecalBatch, 1> batches { batch };

	UploadedSkinPalette palette(2);
	palette.recordCreate(commands);
	CHECK(pass.record(commands, glm::mat4(1.0f), batches, 7u, palette, 0.5f) == 1u);
	const std::vector<Kld::GfxOp> ops = writeOps(commands);
	CHECK(countOps(ops, Kld::Opcode::BindPipeline) == 1u);
	CHECK(countOps(ops, Kld::Opcode::DrawIndexedTriangles) == 1u);
	// The palette storage buffer is bound at slot 0 beside the decal texture.
	bool paletteBound = false;
	for (const Kld::GfxOp& op : ops) {
		if (op.opcode == Kld::Opcode::BindStorageBuffer
			&& op.opt.opBindStorageBuffer.slot == 0u) {
			paletteBound = true;
			CHECK(op.opt.opBindStorageBuffer.buffer == palette.bufferHandle());
			CHECK(op.opt.opBindStorageBuffer.size == palette.sizeBytes());
		}
	}
	CHECK(paletteBound);

	// A texture-form palette on a storage-buffer pass is refused, and a plain pass has no skinned
	// pipeline to draw one with.
	UploadedSkinPaletteTexture texturePalette(2);
	texturePalette.recordCreate(commands);
	CHECK_THROWS(pass.record(commands, glm::mat4(1.0f), batches, 7u, texturePalette, 0.5f));
	DecalMeshPass plain = DecalMeshPass::create(factory);
	REQUIRE(plain.isValid());
	CHECK_FALSE(plain.isSkinnedValid());
	CHECK_THROWS(plain.record(commands, glm::mat4(1.0f), batches, 7u, palette, 0.5f));
}

TEST_CASE("Decal material bindings select base-colour textures and order overlaps",
  "[decals][material][mesh]")
{
	using namespace Lotte;
	using namespace Lotte::Gfx;
	Material::MaterialDescription stone;
	stone.name = "stone";
	stone.textures[static_cast<std::size_t>(Material::TextureSlot::BaseColour)].texture = 0;
	Material::SamplerDescription stoneSampler;
	stoneSampler.filtering = Kld::SamplerFiltering::NEAREST;
	stoneSampler.wrapS = Kld::SamplerWrapping::CLAMP_TO_EDGE;
	stone.samplerOverride = stoneSampler;
	stone.state.queue = Material::RenderQueue::Overlay;
	stone.state.queueOffset = 2;

	Material::MaterialDescription metal;
	metal.name = "metal";
	metal.textures[static_cast<std::size_t>(Material::TextureSlot::BaseColour)].texture = 1;
	Material::SamplerDescription metalSampler;
	metalSampler.filtering = Kld::SamplerFiltering::LINEAR;
	metalSampler.wrapS = Kld::SamplerWrapping::REPEAT;
	metal.samplerOverride = metalSampler;
	metal.state.queue = Material::RenderQueue::Overlay;
	metal.state.queueOffset = -1;

	const std::array<Material::MaterialDescription, 2> materials { stone, metal };
	const std::array<Kld::HandleId, 2> textures { 101u, 202u };
	const std::vector<DecalMaterialBinding> bindings = bindDecalMaterials(materials, textures);
	REQUIRE(bindings.size() == 2u);
	CHECK(bindings[0].material == "stone");
	CHECK(bindings[0].texture == 101u);
	CHECK(bindings[0].sampler == stoneSampler);
	CHECK(bindings[0].queue == Material::RenderQueue::Overlay);
	CHECK(bindings[0].queueOffset == 2);
	CHECK(bindings[1].material == "metal");
	CHECK(bindings[1].texture == 202u);
	CHECK(bindings[1].sampler == metalSampler);
	CHECK(bindings[1].queueOffset == -1);

	CommandBuffer commands;
	ResourceFactory factory(commands);
	DecalMeshPass pass = DecalMeshPass::create(factory);
	REQUIRE(pass.isValid());
	DecalTriangle triangle;
	triangle.b = glm::vec3(1.0f, 0.0f, 0.0f);
	triangle.c = glm::vec3(0.0f, 0.0f, 1.0f);
	DecalBatch stoneBatch;
	stoneBatch.material = "stone";
	stoneBatch.triangles.push_back(triangle);
	DecalBatch metalBatch;
	metalBatch.material = "metal";
	metalBatch.triangles.push_back(triangle);
	const std::array<DecalBatch, 2> batches { stoneBatch, metalBatch };
	CHECK(pass.record(commands, glm::mat4(1.0f), batches, bindings, 0.75f) == 2u);
	const std::vector<Kld::GfxOp> ops = writeOps(commands);
	std::vector<Kld::HandleId> boundTextures;
	std::vector<Kld::HandleId> boundSamplers;
	for (const Kld::GfxOp& op : ops) {
		if (op.opcode == Kld::Opcode::BindTexture)
			boundTextures.push_back(op.opt.opBindTexture.texture);
		if (op.opcode == Kld::Opcode::BindSampler)
			boundSamplers.push_back(op.opt.opBindSampler.sampler);
	}
	// The metal batch has the lower material queue offset, so it draws first.
	REQUIRE(boundTextures.size() == 2u);
	CHECK(boundTextures[0] == 202u);
	CHECK(boundTextures[1] == 101u);
	CHECK(boundSamplers.size() == 2u);
	CHECK(boundSamplers[0] != boundSamplers[1]);
	CHECK(countOps(ops, Kld::Opcode::DrawIndexedTriangles) == 2u);
}

TEST_CASE("Portal pairs teleport the view and own per-depth targets", "[portal][teleport][targets]")
{
	using namespace Lotte;
	using namespace Lotte::Gfx;
	PortalPair pair;
	pair.entry.centre = glm::vec3(0.0f);
	pair.entry.normal = glm::vec3(0.0f, 0.0f, 1.0f);
	pair.entry.halfExtent = glm::vec2(1.0f);
	pair.exit.centre = glm::vec3(10.0f, 0.0f, 0.0f);
	pair.exit.normal = glm::vec3(0.0f, 0.0f, 1.0f);
	pair.exit.halfExtent = glm::vec2(1.0f);
	const glm::mat4 transform = portalTransform(pair.entry, pair.exit);
	CHECK(glm::determinant(glm::mat3(transform)) == Catch::Approx(1.0f).margin(1e-4f));
	const glm::vec3 centre = glm::vec3(transform * glm::fvec4(pair.entry.centre, 1.0f));
	CHECK(glm::length(centre - pair.exit.centre) < 1e-4f);
	const glm::vec3 normal = glm::normalize(glm::mat3(transform) * pair.entry.normal);
	CHECK(glm::length(normal - glm::vec3(0.0f, 0.0f, -1.0f)) < 1e-4f);
	Camera camera;
	camera.setViewMatrix(glm::lookAt(glm::vec3(0.0f, 0.0f, 3.0f), glm::vec3(0.0f),
glm::vec3(0.0f, 1.0f, 0.0f)));
	camera.setPerspective(glm::radians(60.0f), 1.0f, 0.1f, 100.0f);
	const std::vector<PortalChildView> views = buildPortalPairViews(camera, std::array<PortalPair, 1> { pair },
PortalViewSettings { 1u });
	REQUIRE(views.size() == 1u);
	const PortalChildView& child = views.front();
	CHECK(child.parent == -1);
	CHECK(child.portal == 0u);
	CHECK_FALSE(child.windingFlipped);
	CHECK(glm::length(child.eye - glm::vec3(10.0f, 0.0f, -3.0f)) < 1e-4f);
	const float side = glm::dot(glm::vec3(child.clipPlane), child.eye) + child.clipPlane.w;
	CHECK(side <= 0.0f);
	// Geometry beyond the exit portal is kept; geometry behind it (on the virtual eye's side) is clipped.
	Elv::Util::Aabb beyondExit;
	beyondExit.minimum = glm::vec3(9.5f, -0.5f, 0.5f);
	beyondExit.maximum = glm::vec3(10.5f, 0.5f, 1.5f);
	Elv::Util::Aabb behindExit;
	behindExit.minimum = glm::vec3(9.5f, -0.5f, -1.5f);
	behindExit.maximum = glm::vec3(10.5f, 0.5f, -0.5f);
	CHECK(portalBoundsVisible(child, beyondExit));
	CHECK_FALSE(portalBoundsVisible(child, behindExit));
	const glm::mat4 clip = portalClipViewProjection(child);
	const auto insideClip = [&](const glm::vec3& p) {
		const glm::vec4 v = clip * glm::fvec4(p, 1.0f);
		if (!(v.w > 1e-5f)) return false;
		const glm::vec3 ndc = glm::vec3(v) / v.w;
		return std::abs(ndc.x) <= 1.0f && std::abs(ndc.y) <= 1.0f && ndc.z >= 0.0f && ndc.z <= 1.0f;
	};
	CHECK(insideClip(glm::vec3(10.0f, 0.0f, 1.0f)));
	CHECK_FALSE(insideClip(glm::vec3(10.0f, 0.0f, -1.0f)));
	CHECK(buildPortalPairViews(camera, std::array<PortalPair, 1> { pair }, PortalViewSettings { 0u }).empty());

	CommandBuffer commands;
	ResourceFactory factory(commands);
	PortalViewTargets targets = PortalViewTargets::create(factory, 16, 16, 2);
	REQUIRE(targets.isValid());
	CHECK(targets.levelCount() == 2u);
	CHECK(targets.colorImage(0) != 0u);
	CHECK(targets.colorImage(1) != 0u);
	CHECK(targets.colorImage(2) == 0u);
	CHECK(targets.target(2u) == nullptr);
	CHECK_FALSE(targets.target(0u)->hasStencil());
	PortalViewTargets stencilTargets = PortalViewTargets::create(factory, 16, 16, 1,
		Kld::TextureFormat::DEPTH24_STENCIL8);
	REQUIRE(stencilTargets.isValid());
	CHECK(stencilTargets.target(0u)->hasStencil());
	CHECK_THROWS(PortalViewTargets::create(factory, 0, 16, 1));
	CHECK_THROWS(PortalViewTargets::create(factory, 16, 16, 0));
}

TEST_CASE("Mirror material flags produce portal surfaces", "[portal][material]")
{
	using namespace Lotte;
	using namespace Lotte::Gfx;
	Lotte::Material::MaterialDescription material;
	CHECK_FALSE(isMirrorSurface(material));
	CHECK_FALSE(portalSurfaceFromMaterial(material, glm::mat4(1.0f), glm::vec2(1.0f)).has_value());
	material.surfaceFlags = Lotte::Material::surfaceFlag(Lotte::Material::SurfaceFlag::Mirror);
	CHECK(isMirrorSurface(material));
	const glm::mat4 model = glm::translate(glm::mat4(1.0f), glm::vec3(1.0f, 2.0f, 3.0f));
	const std::optional<PortalSurface> surface = portalSurfaceFromMaterial(material, model,
glm::vec2(2.0f, 3.0f));
	REQUIRE(surface.has_value());
	CHECK(surface->centre == glm::vec3(1.0f, 2.0f, 3.0f));
	CHECK(glm::length(surface->normal - glm::vec3(0.0f, 0.0f, 1.0f)) < 1e-4f);
	CHECK(surface->kind == PortalKind::Mirror);
	CHECK(surface->halfExtent == glm::vec2(2.0f, 3.0f));
	CHECK_FALSE(portalSurfaceFromMaterial(material, model, glm::vec2(0.0f, 1.0f)).has_value());
	material.surfaceFlags = Lotte::Material::surfaceFlag(Lotte::Material::SurfaceFlag::Portal);
	const std::optional<PortalSurface> portal = portalSurfaceFromMaterial(material, model,
glm::vec2(1.0f));
	REQUIRE(portal.has_value());
	CHECK(portal->kind == PortalKind::Portal);
}

TEST_CASE("Portal child views clear targets and record culled scene passes",
	"[portal][targets][record]")
{
	using namespace Lotte;
	using namespace Lotte::Gfx;
	Camera camera;
	camera.lookAt(glm::vec3(0.0f, 0.0f, 3.0f), glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f));
	camera.setPerspective(glm::radians(60.0f), 1.0f, 0.1f, 100.0f);
	PortalSurface mirror;
	mirror.centre = glm::vec3(0.0f);
	mirror.normal = glm::vec3(0.0f, 0.0f, 1.0f);
	mirror.halfExtent = glm::vec2(2.0f);
	mirror.kind = PortalKind::Mirror;
	const std::array<PortalSurface, 1> surfaces { mirror };
	const std::vector<PortalChildView> views = buildPortalViews(camera, surfaces,
		PortalViewSettings { 1u });
	REQUIRE(views.size() == 1u);
	CommandBuffer commands;
	ResourceFactory factory(commands);
	PortalViewTargets targets = PortalViewTargets::create(factory, 16, 16, 1);
	REQUIRE(targets.isValid());
	Elv::Util::Aabb inFront;
	inFront.minimum = glm::vec3(-1.0f, -1.0f, 0.5f);
	inFront.maximum = glm::vec3(1.0f, 1.0f, 1.5f);
	Elv::Util::Aabb behind;
	behind.minimum = glm::vec3(-1.0f, -1.0f, -1.5f);
	behind.maximum = glm::vec3(1.0f, 1.0f, -0.5f);
	const std::array<Elv::Util::Aabb, 2> bounds { inFront, behind };
	std::vector<std::size_t> recorded;
	PortalChildPass captured;
	const std::uint32_t draws = recordPortalChildViews(commands, views, targets, bounds,
		[&](CommandBuffer& buffer, const PortalChildPass& pass, std::size_t index) {
			captured = pass;
			recorded.push_back(index);
			(void)buffer;
		});
	CHECK(draws == 1u);
	REQUIRE(recorded.size() == 1u);
	CHECK(recorded[0] == 0u);
	REQUIRE(captured.view == &views.front());
	CHECK(captured.target == targets.target(0));
	CHECK(captured.depth == 0u);
	CHECK(captured.windingFlipped);
	CHECK(captured.viewProjection == portalClipViewProjection(views.front()));
	FrameUniforms parent;
	parent.viewProjection = glm::mat4(2.0f);
	parent.cameraPosition = glm::fvec4(1.0f, 2.0f, 3.0f, 0.0f);
	const FrameUniforms child = portalChildFrame(parent, captured);
	CHECK(child.viewProjection == captured.viewProjection);
	CHECK(glm::length(glm::vec3(child.cameraPosition) - views.front().eye) < 1e-4f);
	const std::vector<Kld::GfxOp> ops = writeOps(commands);
	CHECK(countOps(ops, Kld::Opcode::BeginRenderPass) == 1u);
	CHECK(countOps(ops, Kld::Opcode::EndRenderPass) == 1u);
	// Without culling both boxes reach the callback.
	std::uint32_t uncullable = 0;
	const std::uint32_t all = recordPortalChildViews(commands, views, targets, bounds,
		[&](CommandBuffer&, const PortalChildPass&, std::size_t) { ++uncullable; }, false);
	CHECK(all == 2u);
	CHECK(uncullable == 2u);
}

TEST_CASE("Bézier tessellation pass records hull/domain patch draws", "[bezier][pipeline]")
{
	using namespace Lotte;
	using namespace Lotte::Gfx;
	CommandBuffer commands;
	ResourceFactory factory(commands);
	TessellationPass pass = TessellationPass::create(factory);
	REQUIRE(pass.isValid());
	REQUIRE_NOTHROW(embeddedShader("bezier.vert"));
	REQUIRE_NOTHROW(embeddedShader("bezier.hull"));
	REQUIRE_NOTHROW(embeddedShader("bezier.domain"));
	REQUIRE_NOTHROW(embeddedShader("bezier.frag"));
	pass.record(commands, glm::mat4(1.0f), 4.0f, 9u, 0u, 2u);
	std::vector<Kld::GfxOp> ops = writeOps(commands);
	CHECK(countOps(ops, Kld::Opcode::BindPipeline) == 1u);
	CHECK(countOps(ops, Kld::Opcode::BindUniformBuffer) == 1u);
	CHECK(countOps(ops, Kld::Opcode::DrawPatches) == 1u);
	pass.record(commands, glm::mat4(1.0f), 4.0f, 9u, 0u, 0u);
	ops = writeOps(commands);
	CHECK(countOps(ops, Kld::Opcode::DrawPatches) == 1u);

	// `MeshData::patches()` becomes the control-point streams the pass draws: 16 vertices and
	// 16 indices per patch, the indices `16 * patch + i`.
	MeshData patchMesh { VertexLayoutBuilder {}.with(VertexChannel::Position).build() };
	MeshPatch patch;
	for (std::size_t corner = 0; corner < 16u; ++corner)
		patch.controlPoints[corner] = glm::vec3(float(corner % 4u), 0.0f, float(corner / 4u));
	patchMesh.addPatch(patch);
	patchMesh.addPatch(patch);
	const BezierPatchStream stream = buildBezierPatchStream(patchMesh.patches());
	REQUIRE(stream.isValid());
	CHECK(stream.patchCount == 2u);
	CHECK(stream.vertices.size() == 32u);
	CHECK(stream.indices.size() == 32u);
	CHECK(stream.vertices[16] == patch.controlPoints[0]);
	CHECK(stream.indices[0] == 0u);
	CHECK(stream.indices[15] == 15u);
	CHECK(stream.indices[16] == 16u);
	CHECK(stream.indices[31] == 31u);
	CHECK_FALSE(buildBezierPatchStream({}).isValid());

	// With a control-point vertex buffer the pass binds it at binding 0 before the patch draw.
	pass.record(commands, glm::mat4(1.0f), 4.0f, 9u, 0u, 2u, 0u, 0, 55u, 12u);
	ops = writeOps(commands);
	bool boundVertexStream = false;
	for (const Kld::GfxOp& op : ops) {
		if (op.opcode == Kld::Opcode::BindVertexBuffer) {
			boundVertexStream = true;
			CHECK(op.opt.opBindVertexBuffer.binding == 0u);
			CHECK(op.opt.opBindVertexBuffer.buffer == 55u);
			CHECK(op.opt.opBindVertexBuffer.stride == 12u);
		}
	}
	CHECK(boundVertexStream);
}

TEST_CASE("Hi-Z trace readback feeds the cull list and drops occluded candidates",
  "[occlusion][hiztrace][consumer]")
{
	using namespace Lotte;
	using namespace Lotte::Gfx;
	const glm::mat4 camera =
		glm::orthoRH_ZO(-1.0f, 1.0f, -1.0f, 1.0f, 0.1f, 10.0f);
	const auto worldZ = [](float depth) { return -(0.1f + depth * 9.9f); };
	const auto boxAtDepth = [&](float x0, float y0, float x1, float y1, float nearDepth,
								float farDepth) {
		Elv::Util::Aabb box;
		box.minimum = glm::vec3(x0, y0, worldZ(farDepth));
		box.maximum = glm::vec3(x1, y1, worldZ(nearDepth));
		return box;
	};
	const std::vector<float> wall(16u * 16u, 0.5f);
	HierarchicalDepthBuffer depth(16, 16, DepthPolarity::ZeroIsNear);
	REQUIRE(depth.build(wall));
	const std::vector<Elv::Util::Aabb> boxes {
		boxAtDepth(-0.5f, -0.5f, 0.5f, 0.5f, 0.9f, 0.95f), // 0: behind the wall
		boxAtDepth(-0.2f, -0.2f, 0.2f, 0.2f, 0.2f, 0.25f), // 1: in front of the wall
		boxAtDepth(2.0f, 2.0f, 2.5f, 2.5f, 0.2f, 0.25f),   // 2: outside the frustum
	};
	const std::vector<std::uint8_t> reference = traceHiZ(depth, camera, boxes);
	REQUIRE(reference.size() == 3u);
	CHECK(reference[0] == 1u);
	CHECK(reference[1] == 0u);
	CHECK(reference[2] == 0u);
	const Elv::Util::Frustum frustum = Elv::Util::Frustum::fromViewProjection(
		camera, Elv::Util::ClipDepthRange::ZeroToOne);

	CommandBuffer commands;
	ResourceFactory factory(commands);
	HiZOcclusionConsumer consumer = HiZOcclusionConsumer::create(factory, 8, 256);
	REQUIRE(consumer.isValid());
	CHECK(consumer.maxCandidates() == 8u);
	CHECK(consumer.maxDepthPixels() == 256u);
	CHECK_FALSE(consumer.hasVerdicts());
	CHECK(consumer.verdict(0) == OcclusionVerdict::Unknown);
	std::vector<std::uint32_t> visible(boxes.size(), 99u);
	// Without a verdict only the frustum can reject (box 2 is outside).
	CHECK(consumer.cull(frustum, boxes, visible) == 2u);
	CHECK(visible[0] == 0u);
	CHECK(visible[1] == 1u);

	// The trace records its dispatch and a ReadBuffer whose callback is the consumer.
	CHECK(consumer.record(commands, camera, depth, boxes) == 3u);
	const std::vector<Kld::GfxOp> ops = writeOps(commands);
	CHECK(countOps(ops, Kld::Opcode::DispatchCompute) == 1u);
	const Kld::GfxOp* readbackOp = nullptr;
	for (const Kld::GfxOp& op : ops) {
		if (op.opcode == Kld::Opcode::ReadBuffer) {
			readbackOp = &op;
		}
	}
	REQUIRE(readbackOp != nullptr);
	REQUIRE(readbackOp->opt.opReadBuffer.callback != nullptr);
	CHECK(readbackOp->opt.opReadBuffer.size == 3u * sizeof(std::uint32_t));
	// Feed the callback the GPU verdict words (non-zero = occluded).
	const std::array<std::uint32_t, 3> words { 1u, 0u, 0u };
	readbackOp->opt.opReadBuffer.callback(words.data(),
		static_cast<std::uint32_t>(words.size() * sizeof(std::uint32_t)),
		readbackOp->opt.opReadBuffer.userData);
	CHECK(consumer.resolvedCandidates() == 3u);
	CHECK(consumer.hasVerdicts());
	CHECK(consumer.verdict(0) == OcclusionVerdict::Occluded);
	CHECK(consumer.verdict(1) == OcclusionVerdict::Visible);
	CHECK(consumer.verdict(2) == OcclusionVerdict::Visible);
	CHECK(consumer.verdict(3) == OcclusionVerdict::Unknown);
	std::fill(visible.begin(), visible.end(), 99u);
	CHECK(consumer.cull(frustum, boxes, visible) == 1u);
	CHECK(visible[0] == 1u);

	// The CPU reference feeds the same table.
	consumer.applyVerdicts(reference);
	CHECK(consumer.verdict(0) == OcclusionVerdict::Occluded);
	CHECK(consumer.verdict(1) == OcclusionVerdict::Visible);
	// A shorter payload clears the tail; a null payload clears everything.
	const std::array<std::uint32_t, 2> shorter { 0u, 1u };
	CHECK(consumer.applyReadback(shorter.data(),
		static_cast<std::uint32_t>(shorter.size() * sizeof(std::uint32_t))) == 2u);
	CHECK(consumer.verdict(0) == OcclusionVerdict::Visible);
	CHECK(consumer.verdict(1) == OcclusionVerdict::Occluded);
	CHECK(consumer.verdict(2) == OcclusionVerdict::Unknown);
	CHECK(consumer.applyReadback(nullptr, 12u) == 0u);
	CHECK_FALSE(consumer.hasVerdicts());

	// A trace that cannot run clears stale verdicts instead of leaving them to hide a box.
	consumer.applyVerdicts(reference);
	HierarchicalDepthBuffer unbuilt(16, 16, DepthPolarity::ZeroIsNear);
	CHECK(consumer.record(commands, camera, unbuilt, boxes) == 0u);
	CHECK_FALSE(consumer.hasVerdicts());

	// The verdict overload of cullBoxes matches the consumer's cull path.
	const std::vector<std::uint8_t> verdicts { 1u, 0u, 0u };
	std::vector<std::uint32_t> direct(boxes.size(), 99u);
	CHECK(cullBoxes(frustum, std::span<const std::uint8_t>(verdicts), boxes, direct) == 1u);
	CHECK(direct[0] == 1u);

	// An empty consumer is invalid and records nothing.
	HiZOcclusionConsumer empty;
	CHECK_FALSE(empty.isValid());
	CHECK(empty.record(commands, camera, depth, boxes) == 0u);
}

TEST_CASE("Bézier patch topologies round-trip through the lmesh-family format",
  "[bezier][asset]")
{
	using namespace Lotte::Gfx;
	BezierTopology topology;
	topology.patchesU = 1u;
	topology.patchesV = 1u;
	for (std::uint32_t row = 0; row < 4u; ++row)
		for (std::uint32_t column = 0; column < 4u; ++column)
			topology.controlPoints.emplace_back(float(column) * 0.5f, 0.0f, float(row) * 0.5f);
	REQUIRE(topology.isValid());
	Euph::Io::MemoryDevice device(Elv::Io::Mode::WRITE);
	REQUIRE(writeBezierTopology(device, topology).ok());
	std::vector<std::byte> bytes;
	device.yield(bytes);
	Euph::Io::MemoryDevice reader(Elv::Io::Mode::READ, std::move(bytes));
	const BezierTopologyReadResult result = readBezierTopology(reader);
	REQUIRE(result.ok());
	REQUIRE(result.topology.has_value());
	CHECK(result.topology->patchesU == 1u);
	CHECK(result.topology->patchesV == 1u);
	REQUIRE(result.topology->controlPoints.size() == 16u);
	CHECK(glm::length(result.topology->controlPoints[15] - glm::vec3(1.5f, 0.0f, 1.5f))
		< 1e-5f);
	BezierTopology broken = topology;
	broken.controlPoints.pop_back();
	Euph::Io::MemoryDevice bad(Elv::Io::Mode::WRITE);
	CHECK_FALSE(writeBezierTopology(bad, broken).ok());
	std::vector<std::byte> junk(24, std::byte { 0 });
	Euph::Io::MemoryDevice junkReader(Elv::Io::Mode::READ, std::move(junk));
	CHECK_FALSE(readBezierTopology(junkReader).ok());
}

TEST_CASE("Hi-Z trace reference agrees with the pyramid and records a compute pass",
  "[occlusion][hiztrace]")
{
	using namespace Lotte;
	using namespace Lotte::Gfx;
	const glm::mat4 view = glm::lookAt(glm::vec3(0.0f, 0.0f, 3.0f), glm::vec3(0.0f),
glm::vec3(0.0f, 1.0f, 0.0f));
	const glm::mat4 viewProjection = glm::perspective(glm::radians(60.0f), 1.0f, 0.1f, 100.0f)
		* view;
	Elv::Util::Aabb box;
	box.minimum = glm::vec3(-0.2f);
	box.maximum = glm::vec3(0.2f);
	const std::array<Elv::Util::Aabb, 1> boxes { box };
	const std::vector<float> farPixels(64, 1.0f);
	const std::vector<float> nearPixels(64, 0.0f);
	HierarchicalDepthBuffer farDepth(8, 8, DepthPolarity::ZeroIsNear,
Elv::Util::ClipDepthRange::MinusOneToOne);
	REQUIRE(farDepth.build(farPixels));
	HierarchicalDepthBuffer nearDepth(8, 8, DepthPolarity::ZeroIsNear,
Elv::Util::ClipDepthRange::MinusOneToOne);
	REQUIRE(nearDepth.build(nearPixels));
	CHECK(traceHiZ(farDepth, viewProjection, boxes)[0] == 0u);
	CHECK(traceHiZ(nearDepth, viewProjection, boxes)[0] == 1u);
	HierarchicalDepthBuffer unbuilt(8, 8, DepthPolarity::ZeroIsNear,
Elv::Util::ClipDepthRange::MinusOneToOne);
	CHECK(traceHiZ(unbuilt, viewProjection, boxes)[0] == 0u);
	CommandBuffer commands;
	ResourceFactory factory(commands);
	HiZTracePass pass = HiZTracePass::create(factory, 8, 64);
	REQUIRE(pass.isValid());
	CHECK(pass.record(commands, viewProjection, farDepth, boxes) == 1u);
	std::vector<Kld::GfxOp> ops = writeOps(commands);
	CHECK(countOps(ops, Kld::Opcode::BindComputePipeline) == 1u);
	CHECK(countOps(ops, Kld::Opcode::BindStorageBuffer) == 4u);
	CHECK(countOps(ops, Kld::Opcode::DispatchCompute) == 1u);
	pass.recordReadback(commands, dummyReadback, nullptr);
	ops = writeOps(commands);
	CHECK(countOps(ops, Kld::Opcode::ReadBuffer) == 1u);
	CHECK(pass.record(commands, viewProjection, unbuilt, boxes) == 0u);
	CHECK_THROWS(HiZTracePass::create(factory, 0, 64));
}

TEST_CASE("Hi-Z mip-chain trace samples Texture2D directly and keeps frame history",
  "[occlusion][hiztrace][mip]")
{
	using namespace Lotte;
	using namespace Lotte::Gfx;
	const glm::mat4 camera = glm::orthoRH_ZO(-1.0f, 1.0f, -1.0f, 1.0f, 0.1f, 10.0f);
	Elv::Util::Aabb behind;
	behind.minimum = glm::vec3(-0.5f, -0.5f, -9.5f);
	behind.maximum = glm::vec3(0.5f, 0.5f, -9.0f);
	Elv::Util::Aabb front;
	front.minimum = glm::vec3(-0.2f, -0.2f, -2.5f);
	front.maximum = glm::vec3(0.2f, 0.2f, -2.0f);
	const std::array<Elv::Util::Aabb, 2> boxes { behind, front };

	CommandBuffer commands;
	ResourceFactory factory(commands);
	HdrChainDescription desc;
	desc.width = 32;
	desc.height = 16;
	desc.transmissionEnabled = false;
	desc.depthHierarchyEnabled = true;
	HdrChain chain = HdrChain::create(factory, desc);
	REQUIRE(chain.isValid());
	CHECK(chain.depthHierarchyFarthestImage() != 0u);
	CHECK(chain.depthHierarchyLevels() > 1u);
	chain.recordDepthHierarchy(chain.sceneTarget().depthImage().id());

	HiZOcclusionConsumer consumer = HiZOcclusionConsumer::create(factory, 8, 64, 2u);
	REQUIRE(consumer.isValid());
	CHECK(consumer.frameRingSize() == 2u);
	CHECK(consumer.frameHistoryCount() == 0u);

	CommandBuffer frame0;
	CHECK(consumer.recordHierarchy(frame0, camera, chain.depthHierarchyFarthestImage(),
		32u, 16u, chain.depthHierarchyLevels(), boxes) == 2u);
	const std::vector<Kld::GfxOp> ops0 = writeOps(frame0);
	CHECK(countOps(ops0, Kld::Opcode::BindComputePipeline) == 1u);
	CHECK(countOps(ops0, Kld::Opcode::BindTexture) == 1u);
	CHECK(countOps(ops0, Kld::Opcode::BindStorageBuffer) == 3u);
	CHECK(countOps(ops0, Kld::Opcode::DispatchCompute) == 1u);
	const Kld::GfxOp* rb0 = nullptr;
	for (const Kld::GfxOp& op : ops0) {
		if (op.opcode == Kld::Opcode::ReadBuffer)
			rb0 = &op;
	}
	REQUIRE(rb0 != nullptr);
	const std::array<std::uint32_t, 2> w0 { 1u, 0u };
	rb0->opt.opReadBuffer.callback(w0.data(), sizeof(w0), rb0->opt.opReadBuffer.userData);
	CHECK(consumer.frameHistoryCount() == 1u);
	CHECK(consumer.verdict(0u) == OcclusionVerdict::Occluded);
	CHECK(consumer.verdict(1u) == OcclusionVerdict::Visible);

	CommandBuffer frame1;
	CHECK(consumer.recordHierarchy(frame1, camera, chain.depthHierarchyFarthestImage(),
		32u, 16u, chain.depthHierarchyLevels(), boxes) == 2u);
	const std::vector<Kld::GfxOp> ops1 = writeOps(frame1);
	const Kld::GfxOp* rb1 = nullptr;
	for (const Kld::GfxOp& op : ops1) {
		if (op.opcode == Kld::Opcode::ReadBuffer)
			rb1 = &op;
	}
	REQUIRE(rb1 != nullptr);
	CHECK(rb1->opt.opReadBuffer.buffer != rb0->opt.opReadBuffer.buffer);
	const std::array<std::uint32_t, 2> w1 { 0u, 1u };
	rb1->opt.opReadBuffer.callback(w1.data(), sizeof(w1), rb1->opt.opReadBuffer.userData);
	CHECK(consumer.frameHistoryCount() == 2u);
	CHECK(consumer.verdictAtHistory(0u, 0u) == OcclusionVerdict::Visible);
	CHECK(consumer.verdictAtHistory(0u, 1u) == OcclusionVerdict::Occluded);
	CHECK(consumer.verdictAtHistory(1u, 0u) == OcclusionVerdict::Occluded);
	CHECK(consumer.verdictAtHistory(1u, 1u) == OcclusionVerdict::Visible);
	CHECK(consumer.verdictAtHistory(2u, 0u) == OcclusionVerdict::Unknown);

	// Moving the consumer rebinds readback tags safely.
	HiZOcclusionConsumer moved(std::move(consumer));
	const std::array<std::uint32_t, 2> w2 { 1u, 1u };
	rb0->opt.opReadBuffer.callback(w2.data(), sizeof(w2), rb0->opt.opReadBuffer.userData);
	CHECK(moved.verdict(0u) == OcclusionVerdict::Occluded);
	CHECK(moved.verdict(1u) == OcclusionVerdict::Occluded);
}
