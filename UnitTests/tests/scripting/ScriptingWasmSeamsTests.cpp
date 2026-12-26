#include <catch2/catch_test_macros.hpp>

#include <Elvavena/Io/ElvDataStream.hpp>
#include <Euphemy/Io/EuphMemoryDevice.hpp>
#include <Scripting/Wasm/WasmAgentScheduler.hpp>
#include <Scripting/Wasm/WasmComponentExecutorImpl.hpp>
#include <WasmBase/WasmAgent.hpp>
#include <WasmBase/WasmContinuation.hpp>
#include <WasmBase/WasmModule.hpp>
#include <WasmBase/WasmParseOptions.hpp>
#include <WasmBase/WasmStore.hpp>
#include <WasmBase/WasmTrap.hpp>
#include <WasmBase/WasmValidation.hpp>

#ifdef MH_SCRIPTING_HAS_QUICKJS
#include <quickjs.h>
#include <Scripting/Wasm/WasmContinuationBridge.hpp>
#include <Scripting/Wasm/WasmJsBuiltins.hpp>
#include <Scripting/Wasm/WasmQuickJsBridge.hpp>
#endif

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

void writeWasmSection(Elv::Io::DataStream<Elv::Util::Endian::Little, Elv::Io::Device>& ds,
					  std::uint8_t sectionId,
					  const std::vector<std::uint8_t>& payload)
{
	ds << sectionId;
	ds << static_cast<std::uint8_t>(payload.size());
	for (std::uint8_t b : payload) {
		ds << b;
	}
}

std::vector<std::uint8_t> buildMinimalReflectionModuleBytes()
{
	Euph::Io::MemoryDevice dev(Elv::Io::Mode::READ_WRITE);
	Elv::Io::DataStream<Elv::Util::Endian::Little, Elv::Io::Device> ds(dev);
	// Preamble: \0asm + version 1
	const std::uint8_t magic[8] = { 0x00, 0x61, 0x73, 0x6D, 0x01, 0x00, 0x00, 0x00 };
	for (std::uint8_t b : magic) ds << b;
	// Type section: (func (param i32) (result i32))
	writeWasmSection(ds, 1, { 0x01, 0x60, 0x01, 0x7F, 0x01, 0x7F });
	// Import section: env.f (func type 0)
	writeWasmSection(ds, 2, { 0x01, 0x03, 'e', 'n', 'v', 0x01, 'f', 0x00, 0x00 });
	// Function section: 1 defined func of type 0
	writeWasmSection(ds, 3, { 0x01, 0x00 });
	// Export section: "id" -> func 1
	writeWasmSection(ds, 7, { 0x01, 0x02, 'i', 'd', 0x00, 0x01 });
	// Code section: local.get 0; end
	writeWasmSection(ds, 10, { 0x01, 0x04, 0x00, 0x20, 0x00, 0x0B });

	const std::size_t n = dev.size();
	dev.seek(0, Elv::Io::SeekOrigin::SET);
	std::vector<std::uint8_t> bytes(n);
	if (n > 0) dev.read(bytes.data(), 1, n);
	return bytes;
}

} // namespace

#ifdef MH_SCRIPTING_HAS_QUICKJS
TEST_CASE("ContinuationPromiseBridge marshals wide values and interleaves Promise microtasks",
		  "[scripting][wasm][quickjs][phase5]")
{
	using namespace Mh::Scripting::Wasm;

	JSRuntime* rt = JS_NewRuntime();
	REQUIRE(rt != nullptr);
	JSContext* cx = JS_NewContext(rt);
	REQUIRE(cx != nullptr);

	{
		QuickJsHostBridge hostBridge(cx);
		ContinuationPromiseBridge contBridge(cx, &hostBridge);
		REQUIRE(contBridge.ownerThread() == std::this_thread::get_id());

		// I32 round-trip
		{
			WASM::ContinuationValue in{};
			const std::int32_t expected = -12345;
			std::memcpy(&in.words[0], &expected, sizeof(expected));
			JSValue js = ContinuationPromiseBridge::continuationValueToJs(
				cx, in, WASM::ContinuationValueKind::I32, &hostBridge);
			WASM::ContinuationValue out{};
			REQUIRE(ContinuationPromiseBridge::jsToContinuationValue(
				cx, js, WASM::ContinuationValueKind::I32, &hostBridge, out));
			std::int32_t got = 0;
			std::memcpy(&got, &out.words[0], sizeof(got));
			REQUIRE(got == expected);
			JS_FreeValue(cx, js);
		}

		// I64 <-> BigInt round-trip
		{
			WASM::ContinuationValue in{};
			const std::int64_t expected = -9007199254740999LL;
			std::memcpy(&in.words[0], &expected, sizeof(expected));
			JSValue js = ContinuationPromiseBridge::continuationValueToJs(
				cx, in, WASM::ContinuationValueKind::I64, &hostBridge);
			REQUIRE(JS_IsBigInt(js));
			WASM::ContinuationValue out{};
			REQUIRE(ContinuationPromiseBridge::jsToContinuationValue(
				cx, js, WASM::ContinuationValueKind::I64, &hostBridge, out));
			std::int64_t got = 0;
			std::memcpy(&got, &out.words[0], sizeof(got));
			REQUIRE(got == expected);
			JS_FreeValue(cx, js);
		}

		// F32 / F64 round-trip
		{
			WASM::ContinuationValue in{};
			const float expectedF = 3.25f;
			std::memcpy(&in.words[0], &expectedF, sizeof(expectedF));
			JSValue js = ContinuationPromiseBridge::continuationValueToJs(
				cx, in, WASM::ContinuationValueKind::F32, &hostBridge);
			WASM::ContinuationValue out{};
			REQUIRE(ContinuationPromiseBridge::jsToContinuationValue(
				cx, js, WASM::ContinuationValueKind::F32, &hostBridge, out));
			float gotF = 0.0f;
			std::memcpy(&gotF, &out.words[0], sizeof(gotF));
			REQUIRE(gotF == expectedF);
			JS_FreeValue(cx, js);

			const double expectedD = -42.125;
			std::memcpy(&in.words[0], &expectedD, sizeof(expectedD));
			JSValue jsD = ContinuationPromiseBridge::continuationValueToJs(
				cx, in, WASM::ContinuationValueKind::F64, &hostBridge);
			REQUIRE(ContinuationPromiseBridge::jsToContinuationValue(
				cx, jsD, WASM::ContinuationValueKind::F64, &hostBridge, out));
			double gotD = 0.0;
			std::memcpy(&gotD, &out.words[0], sizeof(gotD));
			REQUIRE(gotD == expectedD);
			JS_FreeValue(cx, jsD);
		}

		// Ref round-trip via QuickJsHostBridge
		{
			JSValue obj = JS_NewObjectProto(cx, JS_NULL);
			JS_SetPropertyStr(cx, obj, "tag", JS_NewInt32(cx, 77));
			void* ref = hostBridge.wrapValue(obj);
			WASM::ContinuationValue in{};
			std::memcpy(&in.words[0], &ref, sizeof(ref));
			JSValue js = ContinuationPromiseBridge::continuationValueToJs(
				cx, in, WASM::ContinuationValueKind::Ref, &hostBridge);
			REQUIRE(QuickJsHostBridge::sameValue(cx, obj, js));
			JS_FreeValue(cx, js);
			JS_FreeValue(cx, obj);
		}

		// V128 <-> Uint8Array(16) round-trip
		{
			WASM::ContinuationValue in{};
			std::uint8_t expected[16];
			for (std::uint8_t i = 0; i < 16; ++i) expected[i] = static_cast<std::uint8_t>(i * 3 + 1);
			std::memcpy(in.words, expected, 16u);
			JSValue js = ContinuationPromiseBridge::continuationValueToJs(
				cx, in, WASM::ContinuationValueKind::V128, &hostBridge);
			WASM::ContinuationValue out{};
			REQUIRE(ContinuationPromiseBridge::jsToContinuationValue(
				cx, js, WASM::ContinuationValueKind::V128, &hostBridge, out));
			std::uint8_t got[16] = {};
			std::memcpy(got, out.words, 16u);
			REQUIRE(std::memcmp(got, expected, 16u) == 0);
			JS_FreeValue(cx, js);
		}

		// Invalid continuation submit rejects its Promise and pump() drains the rejection microtask.
		JSValue p = contBridge.submitContinuation(nullptr);
		REQUIRE(JS_IsObject(p));
		const char* probeJs = "globalThis.__rejected = false;";
		JSValue r0 = JS_Eval(cx, probeJs, std::strlen(probeJs), "<test>", JS_EVAL_TYPE_GLOBAL);
		JS_FreeValue(cx, r0);
		JSValue global = JS_GetGlobalObject(cx);
		JS_SetPropertyStr(cx, global, "__p", JS_DupValue(cx, p));
		const char* attachJs = "__p.catch(() => { globalThis.__rejected = true; });";
		JSValue r1 = JS_Eval(cx, attachJs, std::strlen(attachJs), "<test>", JS_EVAL_TYPE_GLOBAL);
		JS_FreeValue(cx, r1);
		REQUIRE(contBridge.pump() >= 1);
		JSValue flag = JS_GetPropertyStr(cx, global, "__rejected");
		REQUIRE(JS_ToBool(cx, flag) == 1);
		JS_FreeValue(cx, flag);
		JS_SetPropertyStr(cx, global, "__p", JS_UNDEFINED);
		JS_FreeValue(cx, global);
		JS_FreeValue(cx, p);

		// Verify wide hooks copy borrowed payloads cleanly and install both wide+scalar tables.
		const auto& hooks = contBridge.scheduler().hooks();
		REQUIRE(hooks.onSuspended != nullptr);
		REQUIRE(hooks.onCompleted != nullptr);
		REQUIRE(hooks.onSuspendedEx != nullptr);
		REQUIRE(hooks.onCompletedEx != nullptr);
		REQUIRE(hooks.onRejected != nullptr);

		bool handlerCalled = false;
		contBridge.setSuspensionHandler([&](JSContext*, std::int32_t tagId,
											const std::vector<WASM::ContinuationValue>& vals,
											const std::vector<std::uint8_t>& kinds) -> JSValue {
			handlerCalled = (tagId == 9 && vals.size() == 1 && kinds.size() == 1);
			return JS_UNDEFINED;
		});
		WASM::ContinuationValue borrowedVal{};
		const std::int32_t payload = 55;
		std::memcpy(&borrowedVal.words[0], &payload, sizeof(payload));
		const std::uint8_t borrowedKind = static_cast<std::uint8_t>(WASM::ContinuationValueKind::I32);
		hooks.onSuspendedEx(hooks.userData, nullptr, 9, &borrowedVal, 1u, &borrowedKind);
		REQUIRE(handlerCalled);
		REQUIRE(contBridge.suspendedTasks().size() == 1u);

		contBridge.releaseAll();
		hostBridge.releaseAll();
	}

	JS_FreeContext(cx);
	JS_FreeRuntime(rt);
}

TEST_CASE("JsWasmBuiltins implements BigInt, wasm:js-string, UTF-8 codecs, and reflection",
		  "[scripting][wasm][quickjs][phase5]")
{
	using namespace Mh::Scripting::Wasm;

	JSRuntime* rt = JS_NewRuntime();
	REQUIRE(rt != nullptr);
	JSContext* cx = JS_NewContext(rt);
	REQUIRE(cx != nullptr);

	{
		QuickJsHostBridge hostBridge(cx);
		JsWasmBuiltins builtins(cx, hostBridge);
		JsWasmBuiltins::setActiveBuiltins(&builtins);

		// JS-BigInt edge values
		{
			JSValue minV = JsWasmBuiltins::int64ToBigInt(cx, std::numeric_limits<std::int64_t>::min());
			std::int64_t gotMin = 0;
			REQUIRE(JsWasmBuiltins::jsToInt64(cx, minV, gotMin));
			REQUIRE(gotMin == std::numeric_limits<std::int64_t>::min());
			JS_FreeValue(cx, minV);

			JSValue maxU = JsWasmBuiltins::uint64ToBigInt(cx, std::numeric_limits<std::uint64_t>::max());
			std::uint64_t gotMax = 0;
			REQUIRE(JsWasmBuiltins::jsToUint64(cx, maxU, gotMax));
			REQUIRE(gotMax == std::numeric_limits<std::uint64_t>::max());
			JS_FreeValue(cx, maxU);
		}

		// wasm:js-string ops & spec null/non-string trap behavior
		{
			JSValue sA = JS_NewString(cx, "hello");
			JSValue sB = JS_NewString(cx, " world");
			JSValue num = JS_NewInt32(cx, 123);
			void* refA = hostBridge.wrapValue(sA);
			void* refB = hostBridge.wrapValue(sB);
			void* refNum = hostBridge.wrapValue(num);
			JS_FreeValue(cx, sA);
			JS_FreeValue(cx, sB);
			JS_FreeValue(cx, num);

			REQUIRE(builtins.stringTest(nullptr) == 0);
			REQUIRE(builtins.stringTest(refNum) == 0);
			REQUIRE(builtins.stringTest(refA) == 1);
			REQUIRE(builtins.stringCast(refA) == refA);
			REQUIRE_THROWS_AS(builtins.stringCast(nullptr), WASM::Trap);
			REQUIRE_THROWS_AS(builtins.stringCast(refNum), WASM::Trap);

			REQUIRE(builtins.stringEquals(nullptr, nullptr) == 1);
			REQUIRE(builtins.stringEquals(nullptr, refA) == 0);
			REQUIRE(builtins.stringEquals(refA, nullptr) == 0);
			REQUIRE(builtins.stringEquals(refA, refA) == 1);
			REQUIRE(builtins.stringEquals(refA, refB) == 0);
			REQUIRE_THROWS_AS(builtins.stringEquals(refA, refNum), WASM::Trap);

			REQUIRE_THROWS_AS(builtins.stringCompare(nullptr, refA), WASM::Trap);
			REQUIRE_THROWS_AS(builtins.stringLength(nullptr), WASM::Trap);
			REQUIRE_THROWS_AS(builtins.stringLength(refNum), WASM::Trap);

			REQUIRE(builtins.stringLength(refA) == 5u);
			REQUIRE(builtins.stringCharCodeAt(refA, 1u) == static_cast<std::uint32_t>('e'));
			REQUIRE(builtins.stringCompare(refA, refB) > 0); // 'h' > ' '

			void* joined = builtins.stringConcat(refA, refB);
			REQUIRE(builtins.stringLength(joined) == 11u);
			void* sub = builtins.stringSubstring(joined, 6u, 11u);
			REQUIRE(builtins.stringLength(sub) == 5u);
			REQUIRE(builtins.stringCodePointAt(sub, 0u) == static_cast<std::uint32_t>('w'));

			void* fromCp = builtins.stringFromCodePoint(0x1F600u); // surrogate pair
			REQUIRE(builtins.stringLength(fromCp) == 2u);
			REQUIRE(builtins.stringCodePointAt(fromCp, 0u) == 0x1F600u);

			// fromCharCode / fromCharCodeArray / intoCharCodeArray
			const std::uint16_t codes[] = { 'M', 'h', '!' };
			void* fromArr = builtins.stringFromCharCodeArray(codes);
			std::uint16_t outCodes[3] = {};
			REQUIRE(builtins.stringIntoCharCodeArray(fromArr, outCodes) == 3u);
			REQUIRE(outCodes[0] == 'M');
			REQUIRE(outCodes[2] == '!');

			// UTF-8 codec round-trip (ASCII + emoji) & fatal invalid UTF-8 trap
			const auto utf8 = builtins.encodeUtf8(fromCp);
			REQUIRE(utf8.size() == 4u);
			void* decoded = builtins.decodeUtf8(utf8, true);
			REQUIRE(builtins.stringEquals(fromCp, decoded) == 1);

			const std::uint8_t badUtf8[] = { 0xFF, 0xFE };
			REQUIRE_THROWS_AS(builtins.decodeUtf8(badUtf8, true), WASM::Trap);
			void* replaced = builtins.decodeUtf8(badUtf8, false);
			REQUIRE(builtins.stringCharCodeAt(replaced, 0u) == 0xFFFDu);
		}

		// Import registration
		{
			WASM::RegistryImportResolver resolver;
			JsWasmBuiltins::registerJsStringImports(resolver);
			JsWasmBuiltins::registerTextCodecImports(resolver);
			REQUIRE(resolver.moduleRegistry("wasm:js-string").functions.count("cast") == 1u);
			REQUIRE(resolver.moduleRegistry("wasm:js-string").functions.count("equals") == 1u);
			REQUIRE(resolver.moduleRegistry("wasm:text-encoder").functions.count("measureStringAsUTF8") == 1u);
			REQUIRE(resolver.moduleRegistry("wasm:text-decoder").functions.count("decodeStringFromUTF8Array") == 1u);
		}

		// JS Types reflection over a real parsed minimal Wasm module
		{
			const auto wasmBytes = buildMinimalReflectionModuleBytes();
			Euph::Io::MemoryDevice dev(Elv::Io::Mode::READ_WRITE);
			dev.write(wasmBytes.data(), 1, wasmBytes.size());
			dev.seek(0, Elv::Io::SeekOrigin::SET);
			WASM::Store store;
			WASM::Module mod;
			mod.fromFile(dev, WASM::ParseOptions{}, WASM::ValidationOptions{}, store);

			JSValue importsArr = JsWasmBuiltins::buildImportDescriptorsJs(cx, mod);
			JSValue exportsArr = JsWasmBuiltins::buildExportDescriptorsJs(cx, mod);
			REQUIRE(JS_IsArray(importsArr));
			REQUIRE(JS_IsArray(exportsArr));

			JSValue imp0 = JS_GetPropertyUint32(cx, importsArr, 0u);
			JSValue impMod = JS_GetPropertyStr(cx, imp0, "module");
			JSValue impName = JS_GetPropertyStr(cx, imp0, "name");
			JSValue impKind = JS_GetPropertyStr(cx, imp0, "kind");
			const char* cMod = JS_ToCString(cx, impMod);
			const char* cName = JS_ToCString(cx, impName);
			const char* cKind = JS_ToCString(cx, impKind);
			REQUIRE(cMod != nullptr);
			REQUIRE(std::string(cMod) == "env");
			REQUIRE(std::string(cName) == "f");
			REQUIRE(std::string(cKind) == "function");
			JS_FreeCString(cx, cMod);
			JS_FreeCString(cx, cName);
			JS_FreeCString(cx, cKind);
			JS_FreeValue(cx, impMod);
			JS_FreeValue(cx, impName);
			JS_FreeValue(cx, impKind);
			JS_FreeValue(cx, imp0);

			JSValue exp0 = JS_GetPropertyUint32(cx, exportsArr, 0u);
			JSValue expName = JS_GetPropertyStr(cx, exp0, "name");
			JSValue expSig = JS_GetPropertyStr(cx, exp0, "signature");
			JSValue paramCnt = JS_GetPropertyStr(cx, expSig, "paramCount");
			std::int32_t pc = 0;
			JS_ToInt32(cx, &pc, paramCnt);
			const char* ceName = JS_ToCString(cx, expName);
			REQUIRE(std::string(ceName) == "id");
			REQUIRE(pc == 1);
			JS_FreeCString(cx, ceName);
			JS_FreeValue(cx, paramCnt);
			JS_FreeValue(cx, expSig);
			JS_FreeValue(cx, expName);
			JS_FreeValue(cx, exp0);

			JS_FreeValue(cx, importsArr);
			JS_FreeValue(cx, exportsArr);
		}

		JsWasmBuiltins::setActiveBuiltins(nullptr);
		hostBridge.releaseAll();
	}

	JS_FreeContext(cx);
	JS_FreeRuntime(rt);
}
#endif

TEST_CASE("ThreadPoolAgentScheduler handles agents, park/wake/join, poisoning, and realm affinity",
		  "[scripting][wasm][phase5]")
{
	using namespace Mh::Scripting::Wasm;

	ThreadPoolAgentScheduler sched(2);
	sched.setJsRealmThread(std::this_thread::get_id());
	REQUIRE(sched.isOnJsRealmThread());

	auto hooks = sched.makeHooks();
	REQUIRE(hooks.spawn != nullptr);
	REQUIRE(hooks.park != nullptr);
	REQUIRE(hooks.wake != nullptr);
	REQUIRE(hooks.join != nullptr);
	REQUIRE(hooks.step != nullptr);

	std::mutex idsMutex;
	std::set<std::uint64_t> agentIds;
	std::atomic<bool> workerSawJsThread{ false };
	std::atomic<int> completed{ 0 };

	const std::uint64_t id1 = sched.spawnAgent([&](WASM::Agent& agent) {
		REQUIRE(WASM::currentAgent() == &agent);
		if (sched.isOnJsRealmThread()) workerSawJsThread.store(true);
		{
			std::lock_guard<std::mutex> lock(idsMutex);
			agentIds.insert(agent.id());
		}
		completed.fetch_add(1);
	});
	const std::uint64_t id2 = sched.spawnAgent([&](WASM::Agent& agent) {
		REQUIRE(WASM::currentAgent() == &agent);
		if (sched.isOnJsRealmThread()) workerSawJsThread.store(true);
		{
			std::lock_guard<std::mutex> lock(idsMutex);
			agentIds.insert(agent.id());
		}
		completed.fetch_add(1);
	});

	sched.joinAgent(id1);
	sched.joinAgent(id2);
	REQUIRE(completed.load() == 2);
	REQUIRE(agentIds.size() == 2u);
	REQUIRE_FALSE(workerSawJsThread.load());

	// park / wake
	std::atomic<bool> woke{ false };
	const std::uint64_t parkedId = sched.spawnAgent([&](WASM::Agent&) {
		sched.parkAgent(0);
		woke.store(true);
	});
	std::this_thread::sleep_for(std::chrono::milliseconds(15));
	sched.wakeAgent(parkedId);
	sched.joinAgent(parkedId);
	REQUIRE(woke.load());

	// Instance poisoning on trap/exception
	int dummyInstance = 0;
	const std::uint64_t trapId = sched.spawnAgent([&](WASM::Agent&) {
		throw std::runtime_error("concurrent trap boom");
	}, &dummyInstance);
	sched.joinAgent(trapId);
	REQUIRE(sched.isInstancePoisoned(&dummyInstance));
	REQUIRE(sched.poisonReason(&dummyInstance).value_or("") == "concurrent trap boom");
	sched.clearPoison(&dummyInstance);
	REQUIRE_FALSE(sched.isInstancePoisoned(&dummyInstance));
}

TEST_CASE("MhComponentExecutor runs multi-agent work, waitForWork/wake, and suspendCurrent",
		  "[scripting][wasm][phase5]")
{
	using namespace Mh::Scripting::Wasm;

	MhComponentExecutor exec(2);
	REQUIRE_FALSE(exec.singleAgent());
	REQUIRE(exec.availableParallelism() == 2u);

	std::atomic<int> counter{ 0 };
	for (int i = 0; i < 8; ++i) {
		exec.push([&]() { counter.fetch_add(1); });
	}
	exec.runUntilIdle();
	REQUIRE(counter.load() == 8);
	REQUIRE(exec.pending() == 0u);
	REQUIRE(exec.completedCount() >= 8u);

	// waitForWork / wake from another thread
	std::atomic<bool> wakeRan{ false };
	std::thread waker([&]() {
		std::this_thread::sleep_for(std::chrono::milliseconds(15));
		exec.push([&]() { wakeRan.store(true); });
		exec.wake();
	});
	exec.waitForWork();
	waker.join();
	REQUIRE(wakeRan.load());

	// spawnAgent
	std::atomic<bool> spawnedRan{ false };
	exec.spawnAgent([&]() { spawnedRan.store(true); });
	exec.runUntilIdle();
	REQUIRE(spawnedRan.load());

	// suspendCurrent resumes cleanly without throwing or leaking a pending trap
	// even when the calling thread already has an initialized ExecutionState.
	(void)WASM::currentExecutionState();
	REQUIRE_FALSE(WASM::HostContinuation::inContinuation());
	REQUIRE_FALSE(WASM::trapPending());
	std::atomic<bool> resumed{ false };
	REQUIRE_NOTHROW(exec.suspendCurrent([&]() { resumed.store(true); }));
	REQUIRE(resumed.load());
	REQUIRE_FALSE(WASM::trapPending());
}
