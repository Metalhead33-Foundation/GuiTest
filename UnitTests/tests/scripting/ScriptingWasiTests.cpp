/**
 * @file ScriptingWasiTests.cpp
 * @brief Verification of sandboxed WASI 0.1 (Preview 1), 0.2 (Preview 2), and 0.3 (Preview 3).
 */
#include <catch2/catch_test_macros.hpp>

#include <Elvavena/Io/ElvDataStream.hpp>
#include <Euphemy/Io/EuphConstBufferDevice.hpp>
#include <Euphemy/Io/EuphMemoryDevice.hpp>
#include <Euphemy/Io/EuphSocket.hpp>
#include <Euphemy/Io/PhysFS.hpp>
#include <Scripting/Wasm/Wasi/WasiHost.hpp>
#include <Scripting/Wasm/Wasi/WasiHostCore.hpp>
#include <Scripting/Wasm/Wasi/WasiPolicy.hpp>
#include <Scripting/Wasm/Wasi/WasiPreview1.hpp>
#include <Scripting/Wasm/Wasi/WasiPreview2.hpp>
#include <Scripting/Wasm/Wasi/WasiPreview3.hpp>
#include <WasmBase/WasmMemory.hpp>
#include <WasmBase/WasmModule.hpp>
#include <WasmBase/WasmModuleInstance.hpp>
#include <WasmBase/WasmRegistryImportResolver.hpp>
#include <WasmBase/WasmRuntime.hpp>
#include <WasmBase/WasmStore.hpp>
#include <WasmBase/WasmTrap.hpp>
#include <WasmBase/WasmVMContext.hpp>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

using namespace Mh::Scripting::Wasm;
using CV = WASM::ComponentValue;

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

class NonPhysFsSystem final : public Elv::Io::System {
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

struct PhysFsInitGuard {
	PhysFsInitGuard() { PhysFS::System::init(nullptr); }
	~PhysFsInitGuard() { PhysFS::System::deinit(); }
};

struct PhysFsMount {
	PhysFsInitGuard initGuard;
	PhysFS::System fs;
	std::string root;

	explicit PhysFsMount(const std::filesystem::path& dir)
		: root(dir.string())
	{
		fs.mount(root.c_str(), "/", false);
		fs.setWriteDir(root.c_str());
	}
	~PhysFsMount()
	{
		fs.setWriteDir(nullptr);
		fs.unmount(root.c_str());
	}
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

std::vector<CV> callBag(const WASM::ComponentHostImports& imports,
						const std::string& iface,
						const std::string& fn,
						std::vector<CV> args = {},
						std::size_t resultCount = 1)
{
	const auto it = imports.find(iface);
	REQUIRE(it != imports.end());
	REQUIRE(it->second.kind == WASM::ComponentImport::Kind::Instance);
	REQUIRE(it->second.instance != nullptr);
	const auto fit = it->second.instance->functions.find(fn);
	REQUIRE(fit != it->second.instance->functions.end());
	REQUIRE(fit->second.callValues != nullptr);
	std::vector<CV> results(resultCount);
	fit->second.callValues(args, results);
	return results;
}

CV cvU8(std::uint8_t v) { CV c; c.kind = CV::Kind::U8; c.u64 = v; return c; }
CV cvU16(std::uint16_t v) { CV c; c.kind = CV::Kind::U16; c.u64 = v; return c; }
CV cvU64(std::uint64_t v) { CV c; c.kind = CV::Kind::U64; c.u64 = v; return c; }
CV cvStr(std::string s) { CV c; c.kind = CV::Kind::String; c.string = std::move(s); return c; }
CV cvOwn(std::uint32_t h) { CV c; c.kind = CV::Kind::Own; c.discriminant = h; return c; }
CV cvEnum(std::uint32_t t) { CV c; c.kind = CV::Kind::Enum; c.discriminant = t; return c; }
CV cvNone() { CV c; c.kind = CV::Kind::Option; c.hasValue = false; return c; }
CV cvSome(CV v) { CV c; c.kind = CV::Kind::Option; c.hasValue = true; c.elements.push_back(std::move(v)); return c; }
CV cvBytes(std::string_view text)
{
	CV c;
	c.kind = CV::Kind::List;
	for (unsigned char ch : text) {
		c.elements.push_back(cvU8(ch));
	}
	return c;
}
std::string cvBytesToString(const CV& list)
{
	std::string out;
	out.reserve(list.elements.size());
	for (const CV& el : list.elements) {
		out.push_back(static_cast<char>(el.u64 & 0xFFu));
	}
	return out;
}
CV cvFlags(std::initializer_list<bool> bits)
{
	CV c;
	c.kind = CV::Kind::Flags;
	c.flags.assign(bits.begin(), bits.end());
	return c;
}
CV cvIpv4SockAddr(std::uint8_t a, std::uint8_t b, std::uint8_t c, std::uint8_t d,
				  std::uint16_t port)
{
	CV addr;
	addr.kind = CV::Kind::Tuple;
	addr.elements = { cvU8(a), cvU8(b), cvU8(c), cvU8(d) };
	CV v4;
	v4.kind = CV::Kind::Record;
	v4.elements = { cvU16(port), std::move(addr) };
	CV sockAddr;
	sockAddr.kind = CV::Kind::Variant;
	sockAddr.discriminant = 0; // ipv4
	sockAddr.hasValue = true;
	sockAddr.elements.push_back(std::move(v4));
	return sockAddr;
}

std::uint32_t readMemU32(WASM::LinearMemory& mem, std::size_t offset)
{
	std::span<const std::byte> span(reinterpret_cast<const std::byte*>(mem.memoryBase + offset), 4);
	Euph::Io::ConstBufferDevice dev(span);
	Elv::Io::DataStream<Elv::Util::Endian::Little, Euph::Io::ConstBufferDevice> ds(dev);
	std::uint32_t v = 0;
	ds >> v;
	return v;
}

std::uint64_t readMemU64(WASM::LinearMemory& mem, std::size_t offset)
{
	std::span<const std::byte> span(reinterpret_cast<const std::byte*>(mem.memoryBase + offset), 8);
	Euph::Io::ConstBufferDevice dev(span);
	Elv::Io::DataStream<Elv::Util::Endian::Little, Euph::Io::ConstBufferDevice> ds(dev);
	std::uint64_t v = 0;
	ds >> v;
	return v;
}

struct LoopbackHttpServer {
	Euph::Io::Socket listener { Euph::Io::AddressFamily::IPV4, Euph::Io::SocketType::TCP, true };
	std::uint16_t port = 0;
	std::thread thread;

	LoopbackHttpServer()
	{
		auto ep = Euph::Io::Socket::endpointFromIpPort("127.0.0.1", 0);
		REQUIRE(ep.has_value());
		listener.setReuseAddr(true);
		REQUIRE(listener.bindTo(*ep));
		REQUIRE(listener.listenForConnections(4) >= 0);
		auto localPort = listener.localPort();
		REQUIRE(localPort.has_value());
		port = *localPort;
		thread = std::thread([this]() {
			const intptr_t clientFd = listener.acceptConnection();
			if (clientFd < 0) {
				return;
			}
			Euph::Io::Socket client(clientFd, Euph::Io::SocketState::CONNECTED);
			std::array<std::byte, 2048> req {};
			(void)client.read(req.data(), 1, req.size());
			const std::string_view resp =
				"HTTP/1.1 200 OK\r\n"
				"Content-Type: text/plain\r\n"
				"Content-Length: 9\r\n"
				"Connection: close\r\n\r\n"
				"hello-mh!";
			(void)client.write(resp.data(), 1, resp.size());
			client.shutdown(true, true);
		});
	}
	~LoopbackHttpServer()
	{
		listener.shutdown(true, true);
		if (thread.joinable()) {
			thread.join();
		}
	}
};

} // namespace

TEST_CASE("WASI policy enforces PhysFS-only filesystem, network deny-by-default, and opt-in terminal",
		  "[scripting][wasi]")
{
	// Non-PhysFS filesystem must be rejected unconditionally.
	NonPhysFsSystem osFs;
	WasiConfig badCfg;
	badCfg.fileSystem = &osFs;
	REQUIRE_THROWS(WasiHostCore(badCfg));

	// Default network policy denies everything.
	WasiNetworkPolicy policy;
	REQUIRE(policy.isDenyAll());
	REQUIRE(!policy.canResolveHost("localhost"));
	REQUIRE(!policy.canConnectTcp("127.0.0.1", 8080));
	REQUIRE(!policy.canListenTcp("127.0.0.1", 8080));
	REQUIRE(!policy.canSendUdp("127.0.0.1", 8080));
	REQUIRE(!policy.canBindUdp("127.0.0.1", 8080));
	REQUIRE(!policy.canSendHttp("127.0.0.1", 8080));

	// Explicit loopback whitelist unlocks only the requested port range & protocol.
	policy.allowLoopbackTcp(8000, 8010, false);
	REQUIRE(policy.canConnectTcp("127.0.0.1", 8005));
	REQUIRE(!policy.canConnectTcp("127.0.0.1", 9000));
	REQUIRE(!policy.canListenTcp("127.0.0.1", 8005));
	REQUIRE(!policy.canConnectTcp("10.0.0.1", 8005));

	policy.allowDnsHost("*.local.test");
	REQUIRE(policy.canResolveHost("api.local.test"));
	REQUIRE(!policy.canResolveHost("evil.example.com"));

	// Terminal I/O is disabled when terminalSink is null.
	WasiHostCore disabledTerm(WasiConfig {});
	std::array<std::byte, 4> inBuf {};
	REQUIRE(disabledTerm.readStdin(inBuf).value == 0);
	const std::string_view hello = "hello";
	REQUIRE(disabledTerm.writeStdout(std::as_bytes(std::span(hello))).value == 0);
	REQUIRE(disabledTerm.writeStderr(std::as_bytes(std::span(hello))).value == 0);
	REQUIRE(!disabledTerm.isStdinTty());
	REQUIRE(!disabledTerm.isStdoutTty());
	REQUIRE(!disabledTerm.isStderrTty());

	// Opt-in buffer sink captures stdout/stderr and feeds stdin.
	auto sink = std::make_shared<WasiBufferTerminalSink>();
	sink->setStdinData("abc");
	sink->setTty(true, true, false);
	WasiConfig termCfg;
	termCfg.terminalSink = sink;
	WasiHostCore enabledTerm(termCfg);
	REQUIRE(enabledTerm.readStdin(inBuf).value == 3);
	REQUIRE(std::string_view(reinterpret_cast<const char*>(inBuf.data()), 3) == "abc");
	REQUIRE(enabledTerm.writeStdout(std::as_bytes(std::span(hello))).value == hello.size());
	REQUIRE(enabledTerm.writeStderr(std::as_bytes(std::span(hello))).value == hello.size());
	REQUIRE(sink->stdoutString() == "hello");
	REQUIRE(sink->stderrString() == "hello");
	REQUIRE(enabledTerm.isStdinTty());
	REQUIRE(enabledTerm.isStdoutTty());
	REQUIRE(!enabledTerm.isStderrTty());
}

TEST_CASE("WASI 0.1 executes live wasm modules with PhysFS VFS, traversal sandbox, and proc_exit",
		  "[scripting][wasi][preview1]")
{
	if (!haveWasmTools()) {
		WARN("wasm-tools not found; skipping live WASI 0.1 wasm execution test");
		return;
	}

	TempDir dir("mh_wasi_p1");
	PhysFsMount mounted(dir.path);

	auto sink = std::make_shared<WasiBufferTerminalSink>();
	WasiConfig cfg;
	cfg.fileSystem = &mounted.fs;
	cfg.preopens = { WasiPreopen { "/", "/", false } };
	cfg.terminalSink = sink;
	cfg.args = { "prog", "--flag" };
	cfg.env = { { "MODE", "test" } };
	cfg.monotonicClockNow = []() -> std::uint64_t { return 123456789ull; };
	cfg.wallClockNow = []() { return std::pair<std::uint64_t, std::uint32_t> { 1700000000ull, 42u }; };

	WasiHost host(cfg);

	const std::string_view wat = R"(
(module
  (import "wasi_snapshot_preview1" "args_sizes_get" (func $args_sizes_get (param i32 i32) (result i32)))
  (import "wasi_snapshot_preview1" "environ_sizes_get" (func $environ_sizes_get (param i32 i32) (result i32)))
  (import "wasi_snapshot_preview1" "clock_time_get" (func $clock_time_get (param i32 i64 i32) (result i32)))
  (import "wasi_snapshot_preview1" "random_get" (func $random_get (param i32 i32) (result i32)))
  (import "wasi_snapshot_preview1" "fd_write" (func $fd_write (param i32 i32 i32 i32) (result i32)))
  (import "wasi_snapshot_preview1" "proc_exit" (func $proc_exit (param i32)))
  (import "wasi_snapshot_preview1" "path_open" (func $path_open (param i32 i32 i32 i32 i32 i64 i64 i32 i32) (result i32)))
  (import "wasi_snapshot_preview1" "path_create_directory" (func $mkdir (param i32 i32 i32) (result i32)))
  (import "wasi_snapshot_preview1" "fd_close" (func $fd_close (param i32) (result i32)))
  (import "wasi_snapshot_preview1" "fd_seek" (func $fd_seek (param i32 i64 i32 i32) (result i32)))
  (import "wasi_snapshot_preview1" "fd_read" (func $fd_read (param i32 i32 i32 i32) (result i32)))
  (memory (export "memory") 1)
  (data (i32.const 256) "hi!\n")
  (data (i32.const 272) "../escape.txt")
  (data (i32.const 304) "sub")
  (data (i32.const 320) "sub/data.txt")
  (func (export "test_basics") (result i32)
    ;; args_sizes_get -> 0, 4
    (drop (call $args_sizes_get (i32.const 0) (i32.const 4)))
    ;; environ_sizes_get -> 8, 12
    (drop (call $environ_sizes_get (i32.const 8) (i32.const 12)))
    ;; clock_time_get(monotonic=1) -> 16
    (drop (call $clock_time_get (i32.const 1) (i64.const 0) (i32.const 16)))
    ;; random_get(32, 8)
    (drop (call $random_get (i32.const 32) (i32.const 8)))
    ;; iovec at 64 -> { ptr=256, len=4 }
    (i32.store (i32.const 64) (i32.const 256))
    (i32.store (i32.const 68) (i32.const 4))
    ;; fd_write(stdout=1, iovs=64, 1, nwritten=72)
    (call $fd_write (i32.const 1) (i32.const 64) (i32.const 1) (i32.const 72))
  )
  (func (export "test_escape") (result i32)
    (call $path_open (i32.const 3) (i32.const 0) (i32.const 272) (i32.const 13)
                     (i32.const 0) (i64.const 0) (i64.const 0) (i32.const 0) (i32.const 80))
  )
  (func (export "test_vfs") (result i32)
    (local $fd i32)
    ;; mkdir "sub"
    (if (i32.ne (call $mkdir (i32.const 3) (i32.const 304) (i32.const 3)) (i32.const 0))
      (then (return (i32.const -1))))
    ;; open "sub/data.txt" with CREAT|TRUNC (1|8=9) and READ|WRITE rights (2|64=66)
    (if (i32.ne (call $path_open (i32.const 3) (i32.const 0) (i32.const 320) (i32.const 12)
                                 (i32.const 9) (i64.const 66) (i64.const 0) (i32.const 0) (i32.const 80))
                (i32.const 0))
      (then (return (i32.const -2))))
    (local.set $fd (i32.load (i32.const 80)))
    ;; write "hi!\n"
    (i32.store (i32.const 64) (i32.const 256))
    (i32.store (i32.const 68) (i32.const 4))
    (if (i32.ne (call $fd_write (local.get $fd) (i32.const 64) (i32.const 1) (i32.const 72)) (i32.const 0))
      (then (return (i32.const -3))))
    ;; seek back to 0
    (if (i32.ne (call $fd_seek (local.get $fd) (i64.const 0) (i32.const 0) (i32.const 88)) (i32.const 0))
      (then (return (i32.const -4))))
    ;; read into offset 400
    (i32.store (i32.const 64) (i32.const 400))
    (i32.store (i32.const 68) (i32.const 16))
    (if (i32.ne (call $fd_read (local.get $fd) (i32.const 64) (i32.const 1) (i32.const 96)) (i32.const 0))
      (then (return (i32.const -5))))
    (drop (call $fd_close (local.get $fd)))
    (i32.load (i32.const 96))
  )
  (func (export "test_exit") (param $code i32)
    (call $proc_exit (local.get $code))
  )
)
)";
	const auto wasm = assembleWat(wat, "mh_wasi_p1_wat");

	auto runtime = WASM::Runtime::create("sljit");
	REQUIRE(runtime != nullptr);
	auto module = runtime->loadBytes(wasm);
	REQUIRE(module != nullptr);

	WASM::RegistryImportResolver resolver;
	host.attachPreview1(resolver);

	WASM::ModuleInstance& instance = runtime->instantiate(*module, resolver);
	instance.context()->hostData = host.preview1HostData();

	auto basics = instance.exportedFunction("test_basics");
	REQUIRE(basics);
	REQUIRE(WASM::callCallable<std::int32_t>(*basics) == 0);
	REQUIRE(sink->stdoutString() == "hi!\n");

	auto memOpt = instance.exportedMemory("memory");
	REQUIRE(memOpt.has_value());
	WASM::LinearMemory* mem = *memOpt;
	REQUIRE(mem != nullptr);
	REQUIRE(readMemU32(*mem, 0) == 2u); // argc
	REQUIRE(readMemU32(*mem, 8) == 1u); // envc
	REQUIRE(readMemU64(*mem, 16) == 123456789ull);

	// Traversal escape must fail with non-zero errno.
	auto escape = instance.exportedFunction("test_escape");
	REQUIRE(escape);
	REQUIRE(WASM::callCallable<std::int32_t>(*escape) != 0);

	// Full nested VFS create/write/seek/read works inside PhysFS.
	auto vfs = instance.exportedFunction("test_vfs");
	REQUIRE(vfs);
	REQUIRE(WASM::callCallable<std::int32_t>(*vfs) == 4);
	REQUIRE(std::string_view(reinterpret_cast<const char*>(mem->memoryBase + 400), 4) == "hi!\n");

	// proc_exit traps and records exit code.
	auto exitFn = instance.exportedFunction("test_exit");
	REQUIRE(exitFn);
	REQUIRE_THROWS_AS(WASM::callCallable<void>(*exitFn, 7), WASM::Trap);
	REQUIRE(host.exited());
	REQUIRE(host.exitCode() == 7);
}

TEST_CASE("WASI 0.1 supports whitelisted loopback TCP sock_send, sock_recv, and sock_shutdown",
		  "[scripting][wasi][preview1]")
{
	if (!haveWasmTools()) {
		WARN("wasm-tools not found; skipping WASI 0.1 TCP socket test");
		return;
	}

	Euph::Io::Socket listener(Euph::Io::AddressFamily::IPV4, Euph::Io::SocketType::TCP, true);
	auto ep = Euph::Io::Socket::endpointFromIpPort("127.0.0.1", 0);
	REQUIRE(ep.has_value());
	listener.setReuseAddr(true);
	REQUIRE(listener.bindTo(*ep));
	REQUIRE(listener.listenForConnections(1) >= 0);
	auto localPort = listener.localPort();
	REQUIRE(localPort.has_value());
	const std::uint16_t port = *localPort;

	std::string received;
	std::thread server([&]() {
		const intptr_t peerFd = listener.acceptConnection();
		if (peerFd < 0) return;
		Euph::Io::Socket peer(peerFd, Euph::Io::SocketState::CONNECTED);
		std::array<std::byte, 64> buf {};
		const std::size_t n = peer.read(buf.data(), 1, buf.size());
		if (n > 0) {
			received.assign(reinterpret_cast<const char*>(buf.data()), n);
			(void)peer.write(buf.data(), 1, n);
		}
		peer.shutdown(true, true);
	});

	WasiConfig cfg;
	cfg.networkPolicy.allowLoopbackTcp(port, port, false);
	WasiHost host(cfg);
	auto sockRes = host.core().createSocket(
		Euph::Io::AddressFamily::IPV4, Euph::Io::SocketType::TCP);
	REQUIRE(sockRes.ok());
	auto targetEp = Euph::Io::Socket::endpointFromIpPort("127.0.0.1", port);
	REQUIRE(targetEp.has_value());
	REQUIRE(host.core().connectSocket(*sockRes.value, *targetEp, "127.0.0.1").ok());
	const std::int32_t sockFd = host.preview1Context().insertSocket(sockRes.value);
	REQUIRE(sockFd >= 0);

	const std::string_view wat = R"(
(module
  (import "wasi_snapshot_preview1" "sock_send" (func $sock_send (param i32 i32 i32 i32 i32) (result i32)))
  (import "wasi_snapshot_preview1" "sock_recv" (func $sock_recv (param i32 i32 i32 i32 i32 i32) (result i32)))
  (import "wasi_snapshot_preview1" "sock_shutdown" (func $sock_shutdown (param i32 i32) (result i32)))
  (memory (export "memory") 1)
  (data (i32.const 128) "ping!")
  (func (export "echo") (param $fd i32) (result i32)
    (i32.store (i32.const 0) (i32.const 128))
    (i32.store (i32.const 4) (i32.const 5))
    (if (i32.ne (call $sock_send (local.get $fd) (i32.const 0) (i32.const 1) (i32.const 0) (i32.const 16)) (i32.const 0))
      (then (return (i32.const -1))))
    (i32.store (i32.const 32) (i32.const 256))
    (i32.store (i32.const 36) (i32.const 16))
    (if (i32.ne (call $sock_recv (local.get $fd) (i32.const 32) (i32.const 1) (i32.const 0) (i32.const 48) (i32.const 52)) (i32.const 0))
      (then (return (i32.const -2))))
    (drop (call $sock_shutdown (local.get $fd) (i32.const 3)))
    (i32.load (i32.const 48))
  )
)
)";
	struct ThreadJoiner {
		std::thread& t;
		Euph::Io::Socket& l;
		~ThreadJoiner() {
			l.shutdown(true, true);
			if (t.joinable()) t.join();
		}
	} joiner { server, listener };

	const auto wasm = assembleWat(wat, "mh_wasi_p1_tcp");
	auto runtime = WASM::Runtime::create("sljit");
	REQUIRE(runtime != nullptr);
	auto module = runtime->loadBytes(wasm);
	REQUIRE(module != nullptr);

	WASM::RegistryImportResolver resolver;
	host.attachPreview1(resolver);
	WASM::ModuleInstance& instance = runtime->instantiate(*module, resolver);
	instance.context()->hostData = host.preview1HostData();

	auto echo = instance.exportedFunction("echo");
	REQUIRE(WASM::callCallable<std::int32_t>(*echo, sockFd) == 5);
	auto memOpt = instance.exportedMemory("memory");
	REQUIRE(memOpt.has_value());
	WASM::LinearMemory* mem = *memOpt;
	REQUIRE(std::string_view(reinterpret_cast<const char*>(mem->memoryBase + 256), 5) == "ping!");

	server.join();
	listener.shutdown(true, true);
	REQUIRE(received == "ping!");
}

TEST_CASE("WASI 0.2 verifies generated bindings and executes core, PhysFS, socket, and HTTP interfaces",
		  "[scripting][wasi][preview2]")
{
	TempDir dir("mh_wasi_p2");
	PhysFsMount mounted(dir.path);
	LoopbackHttpServer httpServer;

	auto sink = std::make_shared<WasiBufferTerminalSink>();
	sink->setStdinData("from-stdin");
	WasiConfig cfg;
	cfg.fileSystem = &mounted.fs;
	cfg.preopens = { WasiPreopen { "/", "/", false } };
	cfg.terminalSink = sink;
	cfg.args = { "app", "arg1" };
	cfg.env = { { "K", "V" } };
	cfg.networkPolicy.allowLoopbackHttp(httpServer.port, httpServer.port);
	cfg.networkPolicy.allowDnsHost("localhost");

	WasiHost host(cfg);
	WASM::Store store;
	WASM::ComponentHostImports imports;
	host.attachPreview2(store, imports);

	std::string missing;
	REQUIRE(WasiPreview2Host::verifyBindings(imports, &missing));

	// CLI & clocks & random.
	auto args = callBag(imports, "wasi:cli/environment@0.2.0", "get-arguments");
	REQUIRE(args[0].elements.size() == 2u);
	REQUIRE(args[0].elements[1].string == "arg1");
	auto monoNow = callBag(imports, "wasi:clocks/monotonic-clock@0.2.0", "now");
	REQUIRE(monoNow[0].u64 > 0u);
	auto randBytes = callBag(imports, "wasi:random/random@0.2.0", "get-random-bytes", { cvU64(16) });
	REQUIRE(randBytes[0].elements.size() == 16u);

	// Opt-in stdout stream.
	auto stdoutRes = callBag(imports, "wasi:cli/stdout@0.2.0", "get-stdout");
	REQUIRE(stdoutRes[0].kind == CV::Kind::Own);
	(void)callBag(imports, "wasi:io/streams@0.2.0", "[method]output-stream.blocking-write-and-flush",
				  { cvOwn(stdoutRes[0].discriminant), cvBytes("p2-out") });
	REQUIRE(sink->stdoutString() == "p2-out");

	// Filesystem preopen, nested subdir, traversal rejection, read/write.
	auto preopens = callBag(imports, "wasi:filesystem/preopens@0.2.0", "get-directories");
	REQUIRE(preopens[0].elements.size() == 1u);
	const std::uint32_t rootFd = preopens[0].elements[0].elements[0].discriminant;

	auto escapeRes = callBag(imports, "wasi:filesystem/types@0.2.0", "[method]descriptor.open-at",
							 { cvOwn(rootFd), cvFlags({ false }), cvStr("../bad.txt"),
							   cvFlags({ false, false, false, false }), cvFlags({ true, false }) });
	REQUIRE(escapeRes[0].discriminant == 1u); // Err

	auto mkdirRes = callBag(imports, "wasi:filesystem/types@0.2.0", "[method]descriptor.create-directory-at",
							{ cvOwn(rootFd), cvStr("nested") });
	REQUIRE(mkdirRes[0].discriminant == 0u);

	auto openRes = callBag(imports, "wasi:filesystem/types@0.2.0", "[method]descriptor.open-at",
						   { cvOwn(rootFd), cvFlags({ false }), cvStr("nested/file.txt"),
							 cvFlags({ true, false, false, true }), cvFlags({ true, true }) });
	REQUIRE(openRes[0].discriminant == 0u);
	const std::uint32_t fileFd = openRes[0].elements[0].discriminant;

	auto wStream = callBag(imports, "wasi:filesystem/types@0.2.0", "[method]descriptor.write-via-stream",
						   { cvOwn(fileFd), cvU64(0) });
	REQUIRE(wStream[0].discriminant == 0u);
	(void)callBag(imports, "wasi:io/streams@0.2.0", "[method]output-stream.blocking-write-and-flush",
				  { cvOwn(wStream[0].elements[0].discriminant), cvBytes("hello-fs") });

	auto rStream = callBag(imports, "wasi:filesystem/types@0.2.0", "[method]descriptor.read-via-stream",
						   { cvOwn(fileFd), cvU64(0) });
	REQUIRE(rStream[0].discriminant == 0u);
	auto readData = callBag(imports, "wasi:io/streams@0.2.0", "[method]input-stream.blocking-read",
							{ cvOwn(rStream[0].elements[0].discriminant), cvU64(32) });
	REQUIRE(readData[0].discriminant == 0u);
	REQUIRE(cvBytesToString(readData[0].elements[0]) == "hello-fs");

	// Sockets: deny-by-default for non-whitelisted TCP connect.
	auto tcpCreate = callBag(imports, "wasi:sockets/tcp-create-socket@0.2.0", "create-tcp-socket",
							 { cvEnum(0) });
	REQUIRE(tcpCreate[0].discriminant == 0u);
	auto deniedConnect = callBag(imports, "wasi:sockets/tcp@0.2.0", "[method]tcp-socket.start-connect",
								 { cvOwn(tcpCreate[0].elements[0].discriminant), cvOwn(1),
								   cvIpv4SockAddr(10, 0, 0, 1, 80) });
	REQUIRE(deniedConnect[0].discriminant == 1u);

	// HTTP: whitelisted loopback request succeeds against local HttpServer.
	auto fields = callBag(imports, "wasi:http/types@0.2.0", "[constructor]fields");
	auto req = callBag(imports, "wasi:http/types@0.2.0", "[constructor]outgoing-request",
					   { cvOwn(fields[0].discriminant) });
	const std::uint32_t reqH = req[0].discriminant;
	(void)callBag(imports, "wasi:http/types@0.2.0", "[method]outgoing-request.set-scheme",
				  { cvOwn(reqH), cvSome(cvEnum(0)) }); // HTTP
	(void)callBag(imports, "wasi:http/types@0.2.0", "[method]outgoing-request.set-authority",
				  { cvOwn(reqH), cvSome(cvStr("127.0.0.1:" + std::to_string(httpServer.port))) });
	(void)callBag(imports, "wasi:http/types@0.2.0", "[method]outgoing-request.set-path-with-query",
				  { cvOwn(reqH), cvSome(cvStr("/hello")) });

	auto futResp = callBag(imports, "wasi:http/outgoing-handler@0.2.0", "handle",
						   { cvOwn(reqH), cvNone() });
	REQUIRE(futResp[0].discriminant == 0u);
	auto gotResp = callBag(imports, "wasi:http/types@0.2.0", "[method]future-incoming-response.get",
						   { cvOwn(futResp[0].elements[0].discriminant) });
	REQUIRE(gotResp[0].hasValue);
	REQUIRE(gotResp[0].elements[0].discriminant == 0u);
	REQUIRE(gotResp[0].elements[0].elements[0].discriminant == 0u);
	const std::uint32_t respH = gotResp[0].elements[0].elements[0].elements[0].discriminant;
	auto status = callBag(imports, "wasi:http/types@0.2.0", "[method]incoming-response.status",
						  { cvOwn(respH) });
	REQUIRE(status[0].u64 == 200u);
	auto body = callBag(imports, "wasi:http/types@0.2.0", "[method]incoming-response.consume",
						{ cvOwn(respH) });
	auto bodyStream = callBag(imports, "wasi:http/types@0.2.0", "[method]incoming-body.stream",
							  { cvOwn(body[0].elements[0].discriminant) });
	auto bodyBytes = callBag(imports, "wasi:io/streams@0.2.0", "[method]input-stream.blocking-read",
							 { cvOwn(bodyStream[0].elements[0].discriminant), cvU64(64) });
	REQUIRE(cvBytesToString(bodyBytes[0].elements[0]) == "hello-mh!");
}

TEST_CASE("WASI 0.3 verifies generated bindings and exercises async clocks, streams, PhysFS, and HTTP",
		  "[scripting][wasi][preview3]")
{
	TempDir dir("mh_wasi_p3");
	PhysFsMount mounted(dir.path);
	LoopbackHttpServer httpServer;

	auto sink = std::make_shared<WasiBufferTerminalSink>();
	WasiConfig cfg;
	cfg.fileSystem = &mounted.fs;
	cfg.preopens = { WasiPreopen { "/", "/", false } };
	cfg.terminalSink = sink;
	cfg.networkPolicy.allowLoopbackHttp(httpServer.port, httpServer.port);

	WasiHost host(cfg);
	WASM::Store store;
	WASM::ComponentHostImports imports;
	host.attachPreview3(store, imports);

	std::string missing;
	REQUIRE(WasiPreview3Host::verifyBindings(imports, &missing));

	// Clocks: wait-for(0) & timezone.
	(void)callBag(imports, "wasi:clocks/monotonic-clock@0.3.0", "wait-for", { cvU64(0) }, 0);
	auto tzOff = callBag(imports, "wasi:clocks/timezone@0.3.0", "utc-offset",
						 { cvU64(1700000000ull) });
	REQUIRE(tzOff.size() == 1u);

	// Random.
	auto r = callBag(imports, "wasi:random/random@0.3.0", "get-random-u64");
	REQUIRE(r.size() == 1u);

	// Opt-in stdout stream.
	const std::string_view p3Msg = "p3-stream";
	const std::uint32_t outStream = host.preview3().createByteStream(
		std::as_bytes(std::span(p3Msg)), true);
	CV outArg;
	outArg.kind = CV::Kind::Stream;
	outArg.discriminant = outStream;
	(void)callBag(imports, "wasi:cli/stdout@0.3.0", "write-via-stream", { outArg }, 0);
	REQUIRE(sink->stdoutString() == "p3-stream");

	// Filesystem streams + traversal rejection.
	auto preopens = callBag(imports, "wasi:filesystem/preopens@0.3.0", "get-directories");
	const std::uint32_t rootFd = preopens[0].elements[0].elements[0].discriminant;
	auto badOpen = callBag(imports, "wasi:filesystem/types@0.3.0", "[method]descriptor.open-at",
						   { cvOwn(rootFd), cvFlags({ false }), cvStr("../escape"),
							 cvFlags({ false, false, false, false }), cvFlags({ true, false }) });
	REQUIRE(badOpen[0].discriminant == 1u);

	auto openRes = callBag(imports, "wasi:filesystem/types@0.3.0", "[method]descriptor.open-at",
						   { cvOwn(rootFd), cvFlags({ false }), cvStr("p3.txt"),
							 cvFlags({ true, false, false, true }), cvFlags({ true, true }) });
	REQUIRE(openRes[0].discriminant == 0u);
	const std::uint32_t fileFd = openRes[0].elements[0].discriminant;

	const std::string_view filePayload = "async-fs-ok";
	const std::uint32_t wHandle = host.preview3().createByteStream(
		std::as_bytes(std::span(filePayload)), true);
	CV wArg;
	wArg.kind = CV::Kind::Stream;
	wArg.discriminant = wHandle;
	auto wRes = callBag(imports, "wasi:filesystem/types@0.3.0", "[method]descriptor.write-via-stream",
						{ cvOwn(fileFd), wArg, cvU64(0) });
	REQUIRE(wRes[0].discriminant == 0u);

	auto rRes = callBag(imports, "wasi:filesystem/types@0.3.0", "[method]descriptor.read-via-stream",
						{ cvOwn(fileFd), cvU64(0) });
	const std::uint32_t rStreamH = rRes[0].elements[0].discriminant;
	const auto bytes = host.preview3().readStreamBytes(rStreamH);
	REQUIRE(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size())
			== "async-fs-ok");
	const CV futureVal = host.preview3().readFutureValue(rRes[0].elements[1].discriminant);
	REQUIRE(futureVal.discriminant == 0u);

	// Sockets: deny-by-default.
	auto dnsDenied = callBag(imports, "wasi:sockets/ip-name-lookup@0.3.0", "resolve-addresses",
							 { cvStr("example.com") });
	REQUIRE(dnsDenied[0].discriminant == 1u);

	// HTTP: whitelisted loopback request.
	auto fields = callBag(imports, "wasi:http/types@0.3.0", "[constructor]fields");
	const std::uint32_t trailersF = host.preview3().createByteStream({}, true);
	CV trailerArg;
	trailerArg.kind = CV::Kind::Future;
	trailerArg.discriminant = trailersF;
	auto reqPair = callBag(imports, "wasi:http/types@0.3.0", "[static]request.new",
						   { cvOwn(fields[0].discriminant), cvNone(), trailerArg, cvNone() });
	const std::uint32_t reqH = reqPair[0].elements[0].discriminant;
	(void)callBag(imports, "wasi:http/types@0.3.0", "[method]request.set-scheme",
				  { cvOwn(reqH), cvSome(cvEnum(0)) });
	(void)callBag(imports, "wasi:http/types@0.3.0", "[method]request.set-authority",
				  { cvOwn(reqH), cvSome(cvStr("127.0.0.1:" + std::to_string(httpServer.port))) });
	(void)callBag(imports, "wasi:http/types@0.3.0", "[method]request.set-path-with-query",
				  { cvOwn(reqH), cvSome(cvStr("/p3")) });

	auto sendRes = callBag(imports, "wasi:http/client@0.3.0", "send", { cvOwn(reqH) });
	REQUIRE(sendRes[0].discriminant == 0u);
	const std::uint32_t respH = sendRes[0].elements[0].discriminant;
	auto status = callBag(imports, "wasi:http/types@0.3.0", "[method]response.get-status-code",
						  { cvOwn(respH) });
	REQUIRE(status[0].u64 == 200u);
	auto consumed = callBag(imports, "wasi:http/types@0.3.0", "[static]response.consume-body",
							{ cvOwn(respH), trailerArg });
	const auto bodyBytes = host.preview3().readStreamBytes(consumed[0].elements[0].discriminant);
	REQUIRE(std::string_view(reinterpret_cast<const char*>(bodyBytes.data()), bodyBytes.size())
			== "hello-mh!");
}
