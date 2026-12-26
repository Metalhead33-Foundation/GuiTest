#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include <Elvavena/Io/ElvDataSerializationSchema.hpp>
#include <Elvavena/Io/ElvDataStream.hpp>
#include <Elvavena/Io/ElvIoSystem.hpp>
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <Elvavena/Util/Runtime/ElvCrashReport.hpp>
#include <Elvavena/Util/Runtime/ElvLogging.hpp>
#include <Elvavena/Util/Runtime/ElvProfiler.hpp>
#include <Euphemy/Config/EuphConfiguration.hpp>
#include <Euphemy/Io/EuphConstBufferDevice.hpp>
#include <Euphemy/Io/EuphMemoryDevice.hpp>
#include <Euphemy/Io/PhysFS.hpp>
#include <Scripting/Binary/BinaryIo.hpp>
#include <Scripting/Binary/SandboxIoGuard.hpp>
#include <Scripting/Wasm/WasmDiagnosticsBridge.hpp>
#include <Scripting/Wasm/WasmHostObjectRegistry.hpp>
#include <Scripting/Wasm/WasmPhysFsIo.hpp>
#include <Scripting/Wasm/WasmRuntimeHostConfig.hpp>
#include <WasmBase/WasmRegistryImportResolver.hpp>
#include <WasmBase/WasmStore.hpp>
#include <WasmBase/WasmTracing.hpp>

#ifdef MH_SCRIPTING_HAS_QUICKJS
#include <Scripting/Binary/BinaryQuickJs.hpp>
#include <Scripting/QuickJS/JsBindingRuntime.hpp>
#include <Scripting/QuickJS/JsCore.hpp>
#include <Scripting/Wasm/WasmQuickJsBridge.hpp>
#endif

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

class DummyIoSystem final : public Elv::Io::System {
public:
	void addFile(std::string path, std::string contents) { files_[std::move(path)] = std::move(contents); }
	Elv::Io::Device* open(const char* path, Elv::Io::Mode mode) override
	{
		if (!path || mode != Elv::Io::Mode::READ) return nullptr;
		auto it = files_.find(path);
		if (it == files_.end()) return nullptr;
		auto bytes = std::span<const std::byte>(reinterpret_cast<const std::byte*>(it->second.data()), it->second.size());
		return new Euph::Io::ConstBufferDevice(bytes);
	}
	Elv::Io::uDevice openUnique(const char*, Elv::Io::Mode, std::pmr::memory_resource*) override { return {}; }
	Elv::Io::sDevice openShared(const char* path, Elv::Io::Mode mode, std::pmr::memory_resource* memRes) override
	{
		if (!path || mode != Elv::Io::Mode::READ) return {};
		auto it = files_.find(path);
		if (it == files_.end()) return {};
		auto bytes = std::span<const std::byte>(reinterpret_cast<const std::byte*>(it->second.data()), it->second.size());
		return Elv::Util::pmr_make_shared<Euph::Io::ConstBufferDevice>(memRes, bytes);
	}
	bool exists(const char* p) override { return p && files_.count(p) != 0; }
	char separator() const override { return '/'; }
	void enumerate(const char*, bool, FilenameCallback) override {}
	void enumerate(const char*, FilesystemCallback) override {}
	bool isDirectory(const char*) override { return false; }
	bool isSymlink(const char*) override { return false; }
	bool isFile(const char* p) override { return exists(p); }
	bool mkdir(const char*) override { return false; }
	bool remove(const char*) override { return false; }
private:
	std::unordered_map<std::string, std::string> files_;
};

std::vector<std::byte> readAllMemoryDevice(Euph::Io::MemoryDevice& dev)
{
	const std::size_t n = dev.size();
	dev.seek(0, Elv::Io::SeekOrigin::SET);
	std::vector<std::byte> out(n);
	if (n > 0) dev.read(out.data(), 1, n);
	return out;
}

struct ElvSampleRecord {
	std::uint8_t tag = 0;
	std::uint16_t flags = 0;
	std::int32_t count = 0;
	std::uint64_t id = 0;
	std::string name;
	std::array<char, 8> code{};
	std::vector<std::uint32_t> values;
	std::map<std::string, std::int32_t> props;
};

struct PhysFsGuard {
	std::filesystem::path dir;
	PhysFsGuard()
		: dir(std::filesystem::temp_directory_path() / "mh_wasm_physfs_test")
	{
		std::filesystem::remove_all(dir);
		std::filesystem::create_directories(dir);
		PhysFS::System::init(nullptr);
	}
	~PhysFsGuard()
	{
		PhysFS::System::deinit();
		std::error_code ec;
		std::filesystem::remove_all(dir, ec);
	}
};

} // namespace

TEST_CASE("BinaryStream handles LE/BE scalars, batch arrays, and matches ElvDataSerializationSchema byte-for-byte", "[scripting][binary][phase5]")
{
	using namespace Mh::Scripting::Binary;

	// Scalar + batch LE/BE round-trip
	Euph::Io::MemoryDevice dev(Elv::Io::Mode::READ_WRITE);
	BinaryStream stream(dev, Elv::Util::Endian::Little);
	stream.writeBool(true);
	stream.writeInt8(-7);
	stream.writeUint8(250);
	stream.writeInt16(-1234, Elv::Util::Endian::Little);
	stream.writeUint16(0xBEEFu, Elv::Util::Endian::Big);
	stream.writeInt32(-123456, Elv::Util::Endian::Little);
	stream.writeUint32(0x12345678u, Elv::Util::Endian::Big);
	stream.writeInt64(-9007199254740993LL, Elv::Util::Endian::Little);
	stream.writeUint64(0x0102030405060708ULL, Elv::Util::Endian::Big);
	stream.writeFloat32(3.25f, Elv::Util::Endian::Big);
	stream.writeFloat64(-6.5, Elv::Util::Endian::Little);
	const std::vector<std::uint32_t> batchOut{ 10u, 20u, 0xCAFEBABEu };
	stream.writeTypedArray<std::uint32_t>(batchOut, Elv::Util::Endian::Big);
	stream.writeVarString("hello-schema", Elv::Util::Endian::Big);
	stream.writeFixedString("MAGIC", 8);

	stream.seek(0, Elv::Io::SeekOrigin::SET);
	REQUIRE(stream.readBool() == true);
	REQUIRE(stream.readInt8() == -7);
	REQUIRE(stream.readUint8() == 250);
	REQUIRE(stream.readInt16(Elv::Util::Endian::Little) == -1234);
	REQUIRE(stream.readUint16(Elv::Util::Endian::Big) == 0xBEEFu);
	REQUIRE(stream.readInt32(Elv::Util::Endian::Little) == -123456);
	REQUIRE(stream.readUint32(Elv::Util::Endian::Big) == 0x12345678u);
	REQUIRE(stream.readInt64(Elv::Util::Endian::Little) == -9007199254740993LL);
	REQUIRE(stream.readUint64(Elv::Util::Endian::Big) == 0x0102030405060708ULL);
	REQUIRE(stream.readFloat32(Elv::Util::Endian::Big) == Catch::Approx(3.25f));
	REQUIRE(stream.readFloat64(Elv::Util::Endian::Little) == Catch::Approx(-6.5));
	REQUIRE(stream.readTypedArray<std::uint32_t>(3, Elv::Util::Endian::Big) == batchOut);
	REQUIRE(stream.readVarString(Elv::Util::Endian::Big) == "hello-schema");
	REQUIRE(stream.readFixedString(8) == "MAGIC");
	REQUIRE_THROWS_AS(stream.readUint32(Elv::Util::Endian::Little), std::out_of_range);

	// Byte-for-byte parity with Elv::Io::ObjectDefinition::serialize/deserialize
	ElvSampleRecord src;
	src.tag = 42;
	src.flags = 0x1234;
	src.count = -99;
	src.id = 0x0102030405060708ULL;
	src.name = "hero";
	std::memcpy(src.code.data(), "ABCD\0\0\0\0", 8);
	src.values = { 100u, 200u, 300u };
	src.props = { { "hp", 50 }, { "mp", 25 } };

	static const Elv::Io::TypeDefinition kU8{ Elv::Io::DataType::INT8, 0, 0, nullptr, nullptr };
	static const Elv::Io::TypeDefinition kU16{ Elv::Io::DataType::INT16, 0, 0, nullptr, nullptr };
	static const Elv::Io::TypeDefinition kI32{ Elv::Io::DataType::INT32, 0, 0, nullptr, nullptr };
	static const Elv::Io::TypeDefinition kU64{ Elv::Io::DataType::INT64, 0, 0, nullptr, nullptr };
	static const Elv::Io::TypeDefinition kStr{ Elv::Io::DataType::VAR_STRING, 0, 0, Elv::Io::getCompositeOps<std::string>(), nullptr };
	static const Elv::Io::TypeDefinition kNStr{ Elv::Io::DataType::NSTRING, 0, 8, nullptr, nullptr };
	static const Elv::Io::TypeDefinition kVec{ Elv::Io::DataType::VAR_ARRAY, 0, 0, Elv::Io::getCompositeOps<std::vector<std::uint32_t>>(), &kI32 };
	static const Elv::Io::MapTypedef kMapPair{ kStr, kI32 };
	static const Elv::Io::TypeDefinition kMap{ Elv::Io::DataType::MAP, 0, 0, Elv::Io::getCompositeOps<std::map<std::string, std::int32_t>>(), &kMapPair };
	static const Elv::Io::ObjectField kFields[] = {
		{ static_cast<std::uint16_t>(offsetof(ElvSampleRecord, tag)), &kU8 },
		{ static_cast<std::uint16_t>(offsetof(ElvSampleRecord, flags)), &kU16 },
		{ static_cast<std::uint16_t>(offsetof(ElvSampleRecord, count)), &kI32 },
		{ static_cast<std::uint16_t>(offsetof(ElvSampleRecord, id)), &kU64 },
		{ static_cast<std::uint16_t>(offsetof(ElvSampleRecord, name)), &kStr },
		{ static_cast<std::uint16_t>(offsetof(ElvSampleRecord, code)), &kNStr },
		{ static_cast<std::uint16_t>(offsetof(ElvSampleRecord, values)), &kVec },
		{ static_cast<std::uint16_t>(offsetof(ElvSampleRecord, props)), &kMap },
	};
	static const Elv::Io::ObjectDefinition kObjDef{ kFields, std::size(kFields), sizeof(ElvSampleRecord) };

	const std::vector<std::string_view> names{ "tag", "flags", "count", "id", "name", "code", "values", "props" };
	SchemaType dynSchema = schemaFromElvObject(kObjDef, names);
	// Mark count signed so decode yields negative int64
	dynSchema.fields[2].type->scalarKind = ScalarKind::Int32;

	BinaryValue dynVal{ BinaryObjectValue{
		{ "tag", BinaryValue{ std::uint64_t{ 42 } } },
		{ "flags", BinaryValue{ std::uint64_t{ 0x1234 } } },
		{ "count", BinaryValue{ std::int64_t{ -99 } } },
		{ "id", BinaryValue{ std::uint64_t{ 0x0102030405060708ULL } } },
		{ "name", BinaryValue{ std::string("hero") } },
		{ "code", BinaryValue{ std::string("ABCD") } },
		{ "values", BinaryValue{ std::vector<BinaryValue>{
			BinaryValue{ std::uint64_t{ 100 } },
			BinaryValue{ std::uint64_t{ 200 } },
			BinaryValue{ std::uint64_t{ 300 } } } } },
		{ "props", BinaryValue{ BinaryMapValue{
			{ BinaryValue{ std::string("hp") }, BinaryValue{ std::uint64_t{ 50 } } },
			{ BinaryValue{ std::string("mp") }, BinaryValue{ std::uint64_t{ 25 } } } } } },
	} };

	for (Elv::Util::Endian endian : { Elv::Util::Endian::Little, Elv::Util::Endian::Big }) {
		Euph::Io::MemoryDevice elvDev(Elv::Io::Mode::READ_WRITE);
		kObjDef.serialize(elvDev, endian, &src);
		const std::vector<std::byte> elvBytes = readAllMemoryDevice(elvDev);

		Euph::Io::MemoryDevice dynDev(Elv::Io::Mode::READ_WRITE);
		serializeValue(dynDev, endian, dynSchema, dynVal);
		const std::vector<std::byte> dynBytes = readAllMemoryDevice(dynDev);

		REQUIRE(dynBytes == elvBytes);

		dynDev.seek(0, Elv::Io::SeekOrigin::SET);
		const BinaryValue decoded = deserializeValue(dynDev, endian, dynSchema);
		const auto& obj = std::get<BinaryObjectValue>(decoded.data);
		REQUIRE(std::get<std::int64_t>(obj[2].second.data) == -99);
		REQUIRE(std::get<std::string>(obj[4].second.data) == "hero");
		REQUIRE(std::get<std::string>(obj[5].second.data) == "ABCD");
	}
}

#ifdef MH_SCRIPTING_HAS_QUICKJS
TEST_CASE("QuickJS Binary module exposes endian-aware Buffer, batch ops, and Schema", "[scripting][binary][quickjs][phase5]")
{
	DummyIoSystem io;
	JS::Core core(io);
	core.insertRawModule("Binary", [](JSContext* ctx, JSValueConst obj) {
		Mh::Scripting::Binary::registerBinaryQuickJsModule(ctx, obj);
	});
	io.addFile("main.js", R"JS(
		import { Buffer, Schema, Endian } from 'Binary';
		const b = new Buffer(Endian.Little);
		b.writeUint16(0x1234, Endian.Big);
		b.writeInt32(-42, Endian.Little);
		b.writeFloat32(1.5, Endian.Big);
		b.writeArray('u32', [7, 8, 9], Endian.Big);
		b.writeBatch(['u8', 'f64', 'varString'], [200, -3.25, 'ok'], Endian.Little);
		const raw = b.toBytes();
		const r = new Buffer(raw, Endian.Little);
		if (r.readUint16(Endian.Big) !== 0x1234) throw new Error('u16');
		if (r.readInt32(Endian.Little) !== -42) throw new Error('i32');
		if (r.readFloat32(Endian.Big) !== 1.5) throw new Error('f32');
		const arr = r.readArray('u32', 3, Endian.Big);
		if (arr[0] !== 7 || arr[1] !== 8 || arr[2] !== 9) throw new Error('batch arr');
		const mixed = r.readBatch(['u8', 'f64', 'varString'], Endian.Little);
		if (mixed[0] !== 200 || mixed[1] !== -3.25 || mixed[2] !== 'ok') throw new Error('mixed');
		r.dispose();
		b.dispose();

		const s = new Schema({
			type: 'object',
			fields: [
				{ name: 'id', type: 'u32' },
				{ name: 'name', type: 'varString' },
				{ name: 'scores', type: { type: 'varArray', element: 'f32' } },
				{ name: 'code', type: { type: 'fixedString', length: 4 } },
			]
		});
		const enc = s.encode({ id: 99, name: 'mhlib', scores: [1.0, 2.5], code: 'OK' }, Endian.Big);
		const dec = s.decode(enc, Endian.Big);
		if (dec.id !== 99 || dec.name !== 'mhlib' || dec.scores.length !== 2 || dec.scores[1] !== 2.5 || dec.code !== 'OK') {
			throw new Error('schema mismatch');
		}
		s.dispose();
	)JS");
	REQUIRE_NOTHROW(core.run(JS::ModuleFormat::ESModules));
	core.releaseNativeObjects();
}
#endif

TEST_CASE("WasmJIT diagnostics, runtime config, PhysFS IO, and host object seams work", "[scripting][wasm][phase5]")
{
	using namespace Mh::Scripting::Wasm;

	// Seam 7: LogBusDiagnosticBridge
	{
		Elv::Util::LogBus bus;
		Elv::Util::MemoryLogSink sink;
		bus.addSink(sink, Elv::Util::LogSeverity::Trace);
		Elv::Util::CrashReporter crash;
		LogBusDiagnosticBridge bridge(&bus, &crash);

		WASM::RuntimeConfig cfg;
		bridge.attachTo(cfg);
		REQUIRE(cfg.sink != nullptr);
		bridge.attachToCurrentState();
		WASM::clearDiagnostics();
		WASM::Diagnostic diag;
		diag.id = WASM::DiagnosticId::kValidateUnknownType;
		diag.severity = WASM::DiagnosticSeverity::Warning;
		diag.phase = WASM::DiagnosticPhase::Validate;
		diag.message = "bad type";
		WASM::emitDiagnostic(diag);
		REQUIRE(bridge.receivedCount() >= 1);
		REQUIRE(sink.count(Elv::Util::LogSeverity::Warning) >= 1);

		Elv::Util::SubsystemCommands cmds;
		REQUIRE(bridge.registerCommands(cmds, "wasm"));
		std::string cmdOut;
		REQUIRE(cmds.execute("wasm.diagnostics json", [&](std::string_view line) { cmdOut += line; }));
		REQUIRE(cmdOut.find("wasmjit.diagnostic.v1") != std::string::npos);

		bridge.syncCrashReporter();
		const auto ctx = crash.buildReport("unit-test");
		bool foundMeta = false;
		for (const auto& [k, v] : ctx.metadata) {
			if (k == "wasm.diagnostics" && v.find("WASM.VALIDATE.UNKNOWN_TYPE") != std::string::npos) {
				foundMeta = true;
			}
		}
		REQUIRE(foundMeta);
		WASM::setDiagnosticSink(nullptr, nullptr);
	}

	// Seam 8: RuntimeHostConfig
	{
		const std::string ini = "[WasmJit]\nsProfile = scalar\nuFuel = 5000\n";
		Euph::Conf::Configuration parsed;
		parsed.fromString(ini);
		const auto cfg = RuntimeHostConfig::loadFromConfiguration(parsed);
		REQUIRE(cfg.execution.fuel == 5000u);

		WASM::Store store;
		RuntimeHostConfig::applyReservedMemoryPolicy(store);
		REQUIRE(store.memoryAllocationPolicy() == WASM::MemoryAllocationPolicy::Reserved);

		Elv::Util::Profiler profiler;
		profiler.setEnabled(true);
		RuntimeHostConfig hostCfg;
		hostCfg.installProfilerTraceHook(&profiler);
		WASM::traceImmediate(0x42u);
		REQUIRE(hostCfg.traceCount() == 1u);
		REQUIRE(hostCfg.lastTraceImmediate() == 0x42u);
		hostCfg.uninstallProfilerTraceHook();
	}

	// Seam 6: HostObjectRegistry (synthetic GC + opaque native handles + resourceDrops + queued signals)
	{
		WASM::Store store;
		HostObjectRegistry registry(store);
		WASM::HostTypeDefinition def;
		def.kind = WASM::HostTypeKind::Struct;
		def.fields.push_back(WASM::HostFieldDefinition{ WASM::ValueTypeCode::I32, true, false, false });
		const WASM::HostType ht = registry.internType(def);
		const WASM::HostHandle h = registry.createStructHandle(ht);
		REQUIRE(h);
		REQUIRE(registry.syntheticHandles().resolve(h, ht) != nullptr);
		REQUIRE(registry.syntheticHandles().release(h));
		REQUIRE(registry.syntheticHandles().resolve(h, ht) == nullptr);

		auto payload = std::make_shared<int>(1337);
		const WASM::HostHandle nh = registry.nativeHandles().acquire(payload);
		REQUIRE(*registry.nativeHandles().resolve<int>(nh) == 1337);
		REQUIRE(registry.nativeHandles().resolve<double>(nh) == nullptr);
		REQUIRE(registry.nativeHandles().release(nh));
		REQUIRE(registry.nativeHandles().resolve<int>(nh) == nullptr);

		WASM::ComponentInstanceValue bag;
		std::uint32_t droppedId = 0;
		HostObjectRegistry::registerResourceDrop(bag, 7u, [&](std::uint32_t id) { droppedId = id; });
		bag.resourceDrops.at(7u)(99u);
		REQUIRE(droppedId == 99u);

		Elv::Util::Signal<int> sig;
		int seen = 0;
		const auto subId = registry.subscribeSignal(sig, [&](int v) { seen += v; });
		sig.emit(40);
		REQUIRE(seen == 0);
		REQUIRE(registry.pendingSignalCount() == 1u);
		REQUIRE(registry.pumpSignalQueue() == 1u);
		REQUIRE(seen == 40);
		REQUIRE(registry.unsubscribe(subId));
	}

	// PhysFS-only Wasm IO
	{
		DummyIoSystem fakeIo;
		REQUIRE_THROWS_AS(WasmIoContext(&fakeIo), std::runtime_error);

		PhysFsGuard guard;
		PhysFS::System physfs;
		physfs.mount(guard.dir.c_str(), "/", false);
		physfs.setWriteDir(guard.dir.c_str());

		WasmIoContext ioCtx(&physfs);
		REQUIRE_THROWS_AS(ioCtx.openHandle("../escape.bin", 1), std::invalid_argument);
		const std::int32_t wh = ioCtx.openHandle("data.bin", 1);
		REQUIRE(wh >= 1);
		Mh::Scripting::Binary::BinaryStream writer(ioCtx.requireHandle(wh), Elv::Util::Endian::Big);
		writer.writeUint32(0xDEADBEEFu);
		writer.writeFloat32(2.25f);
		ioCtx.closeHandle(wh);

		const std::int32_t rh = ioCtx.openHandle("data.bin", 0);
		REQUIRE(rh >= 1);
		Mh::Scripting::Binary::BinaryStream reader(ioCtx.requireHandle(rh), Elv::Util::Endian::Big);
		REQUIRE(reader.readUint32() == 0xDEADBEEFu);
		REQUIRE(reader.readFloat32() == Catch::Approx(2.25f));
		ioCtx.closeAll();

		WASM::RegistryImportResolver resolver;
		registerPhysFsIoImports(resolver);
		REQUIRE(ioCtx.openCount() == 0u);
	}
}

#ifdef MH_SCRIPTING_HAS_QUICKJS
TEST_CASE("QuickJsHostBridge enforces balanced ownership, SameValue equality, and teardown", "[scripting][wasm][quickjs][phase5]")
{
	DummyIoSystem io;
	JS::Core core(io);
	core.executeWithinContext([&](JSContext& cx) {
		Mh::Scripting::Wasm::QuickJsHostBridge bridge(&cx);
		const WASM::HostBridge hb = bridge.makeBridge();

		JSValue nanVal = JS_NewFloat64(&cx, std::numeric_limits<double>::quiet_NaN());
		JSValue posZero = JS_NewFloat64(&cx, 0.0);
		JSValue negZero = JS_NewFloat64(&cx, -0.0);
		void* hNan1 = bridge.wrapValue(nanVal);
		void* hNan2 = bridge.wrapValue(nanVal);
		void* hPos = bridge.wrapValue(posZero);
		void* hNeg = bridge.wrapValue(negZero);
		JS_FreeValue(&cx, nanVal);
		JS_FreeValue(&cx, posZero);
		JS_FreeValue(&cx, negZero);

		REQUIRE(hb.references.isHostReference(hb.userData, nullptr, hNan1));
		REQUIRE_FALSE(hb.references.isHostReference(hb.userData, nullptr, &cx));
		REQUIRE(hb.references.equals(hb.userData, nullptr, hNan1, hNan2));
		REQUIRE_FALSE(hb.references.equals(hb.userData, nullptr, hPos, hNeg));

		hb.references.retain(hb.userData, nullptr, hNan1);
		hb.references.release(hb.userData, nullptr, hNan1);
		REQUIRE(hb.references.isHostReference(hb.userData, nullptr, hNan1));
		hb.references.release(hb.userData, nullptr, hNan1);
		REQUIRE_FALSE(hb.references.isHostReference(hb.userData, nullptr, hNan1));

		bridge.releaseAll();
		REQUIRE(bridge.liveHandleCount() == 0u);
	});
}
#endif
