#include <Scripting/Wasm/Wasi/WasiPreview3.hpp>

#include "wasi/wasi_preview3_generated.hpp"

#include <WasmBase/WasmTypeStore.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Mh::Scripting::Wasm {

namespace {

using CV = WASM::ComponentValue;

CV makeBool(bool v) { CV out; out.kind = CV::Kind::Bool; out.u64 = v ? 1 : 0; return out; }
CV makeU8(std::uint8_t v) { CV out; out.kind = CV::Kind::U8; out.u64 = v; return out; }
CV makeU16(std::uint16_t v) { CV out; out.kind = CV::Kind::U16; out.u64 = v; return out; }
CV makeU32(std::uint32_t v) { CV out; out.kind = CV::Kind::U32; out.u64 = v; return out; }
CV makeS32(std::int32_t v) { CV out; out.kind = CV::Kind::S32; out.s64 = v; return out; }
CV makeU64(std::uint64_t v) { CV out; out.kind = CV::Kind::U64; out.u64 = v; return out; }
CV makeString(std::string v) { CV out; out.kind = CV::Kind::String; out.string = std::move(v); return out; }
CV makeEnum(std::uint32_t tag) { CV out; out.kind = CV::Kind::Enum; out.discriminant = tag; return out; }
CV makeOwn(std::uint32_t h) { CV out; out.kind = CV::Kind::Own; out.discriminant = h; return out; }
CV makeStream(std::uint32_t h) { CV out; out.kind = CV::Kind::Stream; out.discriminant = h; return out; }
CV makeFuture(std::uint32_t h) { CV out; out.kind = CV::Kind::Future; out.discriminant = h; return out; }
CV makeFlags(std::vector<bool> bits) { CV out; out.kind = CV::Kind::Flags; out.flags = std::move(bits); return out; }
CV makeList(std::vector<CV> elems) { CV out; out.kind = CV::Kind::List; out.elements = std::move(elems); return out; }
CV makeTuple(std::vector<CV> elems) { CV out; out.kind = CV::Kind::Tuple; out.elements = std::move(elems); return out; }
CV makeRecord(std::vector<CV> fields) { CV out; out.kind = CV::Kind::Record; out.elements = std::move(fields); return out; }
CV makeNone() { CV out; out.kind = CV::Kind::Option; out.hasValue = false; return out; }
CV makeSome(CV payload)
{
	CV out; out.kind = CV::Kind::Option; out.hasValue = true; out.elements.push_back(std::move(payload)); return out;
}
CV makeOk() { CV out; out.kind = CV::Kind::Result; out.discriminant = 0; out.hasValue = false; return out; }
CV makeOk(CV payload)
{
	CV out; out.kind = CV::Kind::Result; out.discriminant = 0; out.hasValue = true; out.elements.push_back(std::move(payload)); return out;
}
CV makeErr() { CV out; out.kind = CV::Kind::Result; out.discriminant = 1; out.hasValue = false; return out; }
CV makeErr(CV payload)
{
	CV out; out.kind = CV::Kind::Result; out.discriminant = 1; out.hasValue = true; out.elements.push_back(std::move(payload)); return out;
}
CV makeVariant(std::uint32_t tag, std::optional<CV> payload = std::nullopt)
{
	CV out; out.kind = CV::Kind::Variant; out.discriminant = tag;
	if (payload) { out.hasValue = true; out.elements.push_back(std::move(*payload)); }
	return out;
}
CV makeByteList(std::span<const std::byte> bytes)
{
	std::vector<CV> elems;
	elems.reserve(bytes.size());
	for (std::byte b : bytes) elems.push_back(makeU8(static_cast<std::uint8_t>(b)));
	return makeList(std::move(elems));
}
std::vector<std::byte> extractByteList(const CV& v)
{
	std::vector<std::byte> out;
	out.reserve(v.elements.size());
	for (const CV& el : v.elements) out.push_back(static_cast<std::byte>(el.u64 & 0xFFu));
	return out;
}
CV makeDatetime(std::uint64_t sec, std::uint32_t ns) { return makeRecord({ makeU64(sec), makeU32(ns) }); }
std::uint32_t handleOf(const CV& v) noexcept { return v.discriminant != 0u ? v.discriminant : static_cast<std::uint32_t>(v.u64); }
std::uint64_t flagBit(const CV& v, std::size_t bit) noexcept
{
	if (v.kind == CV::Kind::Flags) {
		if (!v.flags.empty()) return (bit < v.flags.size() && v.flags[bit]) ? 1ull : 0ull;
		return (v.discriminant & (1u << bit)) != 0u ? 1ull : 0ull;
	}
	return (v.u64 & (1ull << bit)) != 0ull ? 1ull : 0ull;
}

std::uint32_t descriptorTypeOf(WasiFileStat::Type t) noexcept
{
	switch (t) {
	case WasiFileStat::Type::CharacterDevice: return 2;
	case WasiFileStat::Type::Directory: return 3;
	case WasiFileStat::Type::Symlink: return 5;
	case WasiFileStat::Type::RegularFile: return 6;
	case WasiFileStat::Type::Socket: return 7;
	default: return 0;
	}
}

CV makeDescriptorStat(const WasiFileStat& st)
{
	return makeRecord({
		makeEnum(descriptorTypeOf(st.type)),
		makeU64(st.linkCount),
		makeU64(st.size),
		makeSome(makeDatetime(static_cast<std::uint64_t>(std::max<std::int64_t>(0, st.accessTimeSec)), 0)),
		makeSome(makeDatetime(static_cast<std::uint64_t>(std::max<std::int64_t>(0, st.modTimeSec)), 0)),
		makeSome(makeDatetime(static_cast<std::uint64_t>(std::max<std::int64_t>(0, st.createTimeSec)), 0)),
	});
}

CV endpointToIpAddress(const Elv::Net::Endpoint& ep)
{
	if (ep.family == AF_INET) {
		std::array<std::uint8_t, 4> a {};
		const auto* in4 = reinterpret_cast<const sockaddr_in*>(ep.storage.data());
		std::memcpy(a.data(), &in4->sin_addr, 4);
		return makeVariant(0, makeTuple({ makeU8(a[0]), makeU8(a[1]), makeU8(a[2]), makeU8(a[3]) }));
	}
	std::array<std::uint16_t, 8> w {};
	const auto* in6 = reinterpret_cast<const sockaddr_in6*>(ep.storage.data());
	const auto* bytes = reinterpret_cast<const std::uint8_t*>(&in6->sin6_addr);
	for (std::size_t i = 0; i < 8; ++i) {
		w[i] = static_cast<std::uint16_t>((std::uint16_t(bytes[i * 2]) << 8) | bytes[i * 2 + 1]);
	}
	return makeVariant(1, makeTuple({ makeU16(w[0]), makeU16(w[1]), makeU16(w[2]), makeU16(w[3]),
									  makeU16(w[4]), makeU16(w[5]), makeU16(w[6]), makeU16(w[7]) }));
}

CV endpointToIpSocketAddress(const Elv::Net::Endpoint& ep)
{
	std::string ip;
	std::uint16_t port = 0;
	if (!Euph::Io::Socket::endpointToIpPort(ep, ip, port)) {
		return makeVariant(0, makeRecord({ makeU16(0), makeTuple({ makeU8(0), makeU8(0), makeU8(0), makeU8(0) }) }));
	}
	if (ep.family == AF_INET) {
		std::array<std::uint8_t, 4> a {};
		const auto* in4 = reinterpret_cast<const sockaddr_in*>(ep.storage.data());
		std::memcpy(a.data(), &in4->sin_addr, 4);
		return makeVariant(0, makeRecord({ makeU16(port), makeTuple({ makeU8(a[0]), makeU8(a[1]), makeU8(a[2]), makeU8(a[3]) }) }));
	}
	std::array<std::uint16_t, 8> w {};
	const auto* in6 = reinterpret_cast<const sockaddr_in6*>(ep.storage.data());
	const auto* bytes = reinterpret_cast<const std::uint8_t*>(&in6->sin6_addr);
	for (std::size_t i = 0; i < 8; ++i) {
		w[i] = static_cast<std::uint16_t>((std::uint16_t(bytes[i * 2]) << 8) | bytes[i * 2 + 1]);
	}
	return makeVariant(1, makeRecord({
		makeU16(port), makeU32(0),
		makeTuple({ makeU16(w[0]), makeU16(w[1]), makeU16(w[2]), makeU16(w[3]),
					makeU16(w[4]), makeU16(w[5]), makeU16(w[6]), makeU16(w[7]) }),
		makeU32(0)
	}));
}

std::optional<Elv::Net::Endpoint> ipSocketAddressToEndpoint(const CV& v)
{
	if (v.elements.empty()) return std::nullopt;
	const CV& rec = v.elements[0];
	if (v.discriminant == 0 && rec.elements.size() >= 2 && rec.elements[1].elements.size() >= 4) {
		const auto port = static_cast<std::uint16_t>(rec.elements[0].u64);
		const auto& t = rec.elements[1].elements;
		std::string ip = std::to_string(t[0].u64 & 0xFFu) + "." + std::to_string(t[1].u64 & 0xFFu)
			+ "." + std::to_string(t[2].u64 & 0xFFu) + "." + std::to_string(t[3].u64 & 0xFFu);
		return Euph::Io::Socket::endpointFromIpPort(ip, port);
	}
	if (v.discriminant == 1 && rec.elements.size() >= 3 && rec.elements[2].elements.size() >= 8) {
		const auto port = static_cast<std::uint16_t>(rec.elements[0].u64);
		const auto& t = rec.elements[2].elements;
		std::array<std::uint8_t, 16> raw {};
		for (std::size_t i = 0; i < 8; ++i) {
			const auto w = static_cast<std::uint16_t>(t[i].u64);
			raw[i * 2] = static_cast<std::uint8_t>((w >> 8) & 0xFFu);
			raw[i * 2 + 1] = static_cast<std::uint8_t>(w & 0xFFu);
		}
		char buf[INET6_ADDRSTRLEN] {};
		if (inet_ntop(AF_INET6, raw.data(), buf, sizeof(buf)) != nullptr) {
			return Euph::Io::Socket::endpointFromIpPort(buf, port);
		}
	}
	return std::nullopt;
}

std::string httpMethodString(const CV& v)
{
	switch (v.discriminant) {
	case 0: return "GET";
	case 1: return "HEAD";
	case 2: return "POST";
	case 3: return "PUT";
	case 4: return "DELETE";
	case 5: return "CONNECT";
	case 6: return "OPTIONS";
	case 7: return "TRACE";
	case 8: return "PATCH";
	default: return !v.elements.empty() ? v.elements[0].string : "GET";
	}
}

std::string httpSchemeString(const CV& v)
{
	switch (v.discriminant) {
	case 0: return "http";
	case 1: return "https";
	default: return !v.elements.empty() ? v.elements[0].string : "http";
	}
}

std::uint32_t p3SocketError(WasiError err) noexcept
{
	// Matches sockets-types.error-code in wasi-preview3.wit (no concurrency-conflict/not-in-progress/would-block/new-socket-limit).
	switch (err) {
	case WasiError::Access:
	case WasiError::NotPermitted: return 1;
	case WasiError::NotSupported: return 2;
	case WasiError::Invalid: return 3;
	case WasiError::Timeout: return 5;
	case WasiError::AddressNotBindable: return 7;
	case WasiError::AddressInUse: return 8;
	case WasiError::ConnectionRefused: return 10;
	case WasiError::ConnectionReset: return 11;
	case WasiError::ConnectionAborted: return 12;
	case WasiError::NameUnresolvable: return 14;
	default: return 0;
	}
}

WASM::ComponentFunction makeFn(
	std::function<void(std::span<const CV>, std::span<CV>)> fn, bool isAsync = false)
{
	WASM::ComponentFunction cf;
	cf.options.async = isAsync;
	cf.callValues = std::move(fn);
	return cf;
}

void registerWithAliases(WASM::ComponentHostImports& imports,
						 std::string_view canonicalBase,
						 std::string_view preview3Name,
						 const std::shared_ptr<WASM::ComponentInstanceValue>& bag)
{
	static constexpr std::array<std::string_view, 3> kVersions {
		"", "@0.3.0", "@0.3.0-rc-2025-09-16"
	};
	WASM::ComponentImport entry;
	entry.kind = WASM::ComponentImport::Kind::Instance;
	entry.instance = bag;
	for (std::string_view ver : kVersions) {
		imports[std::string(canonicalBase) + std::string(ver)] = entry;
	}
	imports["wasi:preview3/" + std::string(preview3Name) + "@0.3.0"] = entry;
}

WASM::TypeId mintResource(WASM::Store& store)
{
	WASM::ComponentResourcePayload payload;
	payload.rep.opcode = WASM::ValueTypeCode::I32;
	payload.abstract = true;
	return store.types().store().addComponentResource(payload);
}

} // namespace

struct WasiPreview3Host::Impl {
	explicit Impl(WasiHostCore& core) : core(core) {}

	WasiHostCore& core;
	WASM::ComponentInstanceHandle* asyncHandle = nullptr;
	std::uint32_t nextHandle = 1;

	struct ByteStream {
		std::vector<std::byte> bytes;
		bool closed = false;
	};
	struct DirStream {
		std::vector<WasiDirEntry> entries;
		bool closed = false;
	};
	struct FieldsState {
		std::vector<std::pair<std::string, std::vector<std::byte>>> entries;
	};
	struct RequestState {
		std::uint32_t headersHandle = 0;
		std::uint32_t bodyStreamHandle = 0;
		bool hasBody = false;
		std::uint32_t trailersFuture = 0;
		std::optional<std::uint32_t> optionsHandle;
		std::string method = "GET";
		std::string scheme = "http";
		std::string authority;
		std::string pathWithQuery = "/";
	};
	struct RequestOptionsState {
		std::optional<std::uint64_t> connectTimeoutNs;
		std::optional<std::uint64_t> firstByteTimeoutNs;
		std::optional<std::uint64_t> betweenBytesTimeoutNs;
	};
	struct ResponseState {
		std::uint16_t status = 200;
		std::uint32_t headersHandle = 0;
		std::uint32_t bodyStreamHandle = 0;
		bool hasBody = false;
		std::uint32_t trailersFuture = 0;
	};

	std::unordered_map<std::uint32_t, ByteStream> byteStreams;
	std::unordered_map<std::uint32_t, DirStream> dirStreams;
	std::unordered_map<std::uint32_t, CV> futures;
	std::unordered_map<std::uint32_t, std::shared_ptr<WasiOpenFile>> descriptors;
	std::unordered_map<std::uint32_t, std::shared_ptr<WasiOpenSocket>> tcpSockets;
	std::unordered_map<std::uint32_t, std::shared_ptr<WasiOpenSocket>> udpSockets;
	std::unordered_map<std::uint32_t, FieldsState> fields;
	std::unordered_map<std::uint32_t, RequestOptionsState> requestOptions;
	std::unordered_map<std::uint32_t, RequestState> requests;
	std::unordered_map<std::uint32_t, ResponseState> responses;
	std::unordered_map<std::uint32_t, std::uint8_t> terminals;

	std::uint32_t alloc() { return nextHandle++; }

	std::uint32_t makeFuture(CV value)
	{
		const std::uint32_t h = alloc();
		futures.emplace(h, std::move(value));
		return h;
	}

	std::uint32_t makeByteStream(std::span<const std::byte> initial = {}, bool closed = false)
	{
		const std::uint32_t h = alloc();
		ByteStream st;
		st.bytes.assign(initial.begin(), initial.end());
		st.closed = closed;
		byteStreams.emplace(h, std::move(st));
		return h;
	}
};

WasiPreview3Host::WasiPreview3Host(WasiHostCore& core)
	: core_(core)
	, impl_(std::make_unique<Impl>(core))
{
}

WasiPreview3Host::~WasiPreview3Host() = default;

bool WasiPreview3Host::verifyBindings(const WASM::ComponentHostImports& imports,
									  std::string* missingOut)
{
	return WASM::Bindings::Generated::wasi_preview3::verifyInterfaceBindings(imports, missingOut);
}

std::vector<std::byte> WasiPreview3Host::readStreamBytes(std::uint32_t streamHandle)
{
	auto it = impl_->byteStreams.find(streamHandle);
	if (it == impl_->byteStreams.end()) return {};
	std::vector<std::byte> out = std::move(it->second.bytes);
	it->second.bytes.clear();
	return out;
}

void WasiPreview3Host::writeStreamBytes(std::uint32_t streamHandle, std::span<const std::byte> data)
{
	auto it = impl_->byteStreams.find(streamHandle);
	if (it == impl_->byteStreams.end()) return;
	it->second.bytes.insert(it->second.bytes.end(), data.begin(), data.end());
}

void WasiPreview3Host::closeStream(std::uint32_t streamHandle)
{
	auto it = impl_->byteStreams.find(streamHandle);
	if (it != impl_->byteStreams.end()) it->second.closed = true;
}

std::uint32_t WasiPreview3Host::createByteStream(std::span<const std::byte> initial, bool closed)
{
	return impl_->makeByteStream(initial, closed);
}

std::vector<WasiDirEntry> WasiPreview3Host::readDirectoryStream(std::uint32_t streamHandle)
{
	auto it = impl_->dirStreams.find(streamHandle);
	if (it == impl_->dirStreams.end()) return {};
	return it->second.entries;
}

CV WasiPreview3Host::readFutureValue(std::uint32_t futureHandle)
{
	auto it = impl_->futures.find(futureHandle);
	if (it == impl_->futures.end()) return makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(WasiError::BadDescriptor)));
	return it->second;
}

void WasiPreview3Host::attach(WASM::Store& store, WASM::ComponentHostImports& imports,
							  WASM::ComponentInstanceHandle* asyncHandle)
{
	Impl& self = *impl_;
	self.asyncHandle = asyncHandle;

	const WASM::TypeId termInType = mintResource(store);
	const WASM::TypeId termOutType = mintResource(store);
	const WASM::TypeId descriptorType = mintResource(store);
	const WASM::TypeId tcpSocketType = mintResource(store);
	const WASM::TypeId udpSocketType = mintResource(store);
	const WASM::TypeId fieldsType = mintResource(store);
	const WASM::TypeId reqOptsType = mintResource(store);
	const WASM::TypeId requestType = mintResource(store);
	const WASM::TypeId responseType = mintResource(store);

	// 1. wasi:clocks/{monotonic-clock, wall-clock, timezone}@0.3.0
	auto mono = std::make_shared<WASM::ComponentInstanceValue>();
	mono->functions["now"] = makeFn([&self](auto, auto out) { out[0] = makeU64(self.core.monotonicNowNs()); });
	mono->functions["get-resolution"] = makeFn([&self](auto, auto out) { out[0] = makeU64(self.core.monotonicResolutionNs()); });
	mono->functions["wait-for"] = makeFn([&self](auto args, auto) { self.core.sleepNs(args[0].u64); }, true);
	mono->functions["wait-until"] = makeFn([&self](auto args, auto) {
		const std::uint64_t now = self.core.monotonicNowNs();
		if (args[0].u64 > now) self.core.sleepNs(args[0].u64 - now);
	}, true);
	registerWithAliases(imports, "wasi:clocks/monotonic-clock", "monotonic-clock", mono);

	auto wall = std::make_shared<WASM::ComponentInstanceValue>();
	wall->functions["now"] = makeFn([&self](auto, auto out) {
		const auto [s, ns] = self.core.wallClockNow();
		out[0] = makeDatetime(s, ns);
	});
	wall->functions["get-resolution"] = makeFn([&self](auto, auto out) {
		const auto [s, ns] = self.core.wallClockResolution();
		out[0] = makeDatetime(s, ns);
	});
	registerWithAliases(imports, "wasi:clocks/wall-clock", "wall-clock", wall);

	auto tz = std::make_shared<WASM::ComponentInstanceValue>();
	tz->functions["display"] = makeFn([&self](auto args, auto out) {
		const std::uint64_t secs = !args[0].elements.empty() ? args[0].elements[0].u64 : 0;
		const WasiTimezoneInfo info = self.core.timezoneAt(secs);
		out[0] = makeRecord({ makeS32(info.utcOffsetSeconds), makeString(info.name), makeBool(info.inDst) });
	});
	tz->functions["utc-offset"] = makeFn([&self](auto args, auto out) {
		const std::uint64_t secs = !args[0].elements.empty() ? args[0].elements[0].u64 : 0;
		out[0] = makeS32(self.core.timezoneAt(secs).utcOffsetSeconds);
	});
	registerWithAliases(imports, "wasi:clocks/timezone", "timezone", tz);

	// 2. wasi:random/*@0.3.0
	auto randMod = std::make_shared<WASM::ComponentInstanceValue>();
	randMod->functions["get-random-bytes"] = makeFn([&self](auto args, auto out) {
		std::vector<std::byte> buf(std::min<std::size_t>(static_cast<std::size_t>(args[0].u64), 1024u * 1024u));
		self.core.fillRandomBytes(buf);
		out[0] = makeByteList(buf);
	});
	randMod->functions["get-random-u64"] = makeFn([&self](auto, auto out) { out[0] = makeU64(self.core.randomU64()); });
	registerWithAliases(imports, "wasi:random/random", "random", randMod);

	auto insecMod = std::make_shared<WASM::ComponentInstanceValue>();
	insecMod->functions["get-insecure-random-bytes"] = makeFn([&self](auto args, auto out) {
		std::vector<std::byte> buf(std::min<std::size_t>(static_cast<std::size_t>(args[0].u64), 1024u * 1024u));
		self.core.fillInsecureBytes(buf);
		out[0] = makeByteList(buf);
	});
	insecMod->functions["get-insecure-random-u64"] = makeFn([&self](auto, auto out) { out[0] = makeU64(self.core.insecureU64()); });
	registerWithAliases(imports, "wasi:random/insecure", "insecure", insecMod);

	auto seedMod = std::make_shared<WASM::ComponentInstanceValue>();
	seedMod->functions["get-insecure-seed"] = makeFn([&self](auto, auto out) {
		const auto [a, b] = self.core.insecureSeed();
		out[0] = makeTuple({ makeU64(a), makeU64(b) });
	});
	registerWithAliases(imports, "wasi:random/insecure-seed", "insecure-seed", seedMod);

	// 3. wasi:cli/*@0.3.0
	auto cliEnv = std::make_shared<WASM::ComponentInstanceValue>();
	cliEnv->functions["get-environment"] = makeFn([&self](auto, auto out) {
		std::vector<CV> list;
		for (const auto& [k, v] : self.core.env()) list.push_back(makeTuple({ makeString(k), makeString(v) }));
		out[0] = makeList(std::move(list));
	});
	cliEnv->functions["get-arguments"] = makeFn([&self](auto, auto out) {
		std::vector<CV> list;
		for (const auto& a : self.core.args()) list.push_back(makeString(a));
		out[0] = makeList(std::move(list));
	});
	cliEnv->functions["get-initial-cwd"] = makeFn([&self](auto, auto out) {
		out[0] = self.core.initialCwd() ? makeSome(makeString(*self.core.initialCwd())) : makeNone();
	});
	registerWithAliases(imports, "wasi:cli/environment", "environment", cliEnv);

	auto cliExit = std::make_shared<WASM::ComponentInstanceValue>();
	cliExit->functions["exit"] = makeFn([&self](auto args, auto) {
		self.core.recordExit(args[0].discriminant == 0 ? 0 : 1, false);
	});
	cliExit->functions["exit-with-code"] = makeFn([&self](auto args, auto) {
		self.core.recordExit(static_cast<std::int32_t>(args[0].u64 & 0xFFu), false);
	});
	registerWithAliases(imports, "wasi:cli/exit", "exit", cliExit);

	auto cliIn = std::make_shared<WASM::ComponentInstanceValue>();
	cliIn->functions["read-via-stream"] = makeFn([&self](auto, auto out) {
		std::vector<std::byte> buf(65536);
		if (!self.core.hasTerminalSink()) {
			out[0] = makeStream(self.makeByteStream({}, true));
			return;
		}
		const auto r = self.core.readStdin(buf);
		buf.resize(r.ok() ? r.value : 0);
		out[0] = makeStream(self.makeByteStream(buf, true));
	});
	registerWithAliases(imports, "wasi:cli/stdin", "stdin", cliIn);

	auto cliOut = std::make_shared<WASM::ComponentInstanceValue>();
	cliOut->functions["write-via-stream"] = makeFn([&self](auto args, auto) {
		if (!self.core.hasTerminalSink()) return;
		const auto it = self.byteStreams.find(handleOf(args[0]));
		if (it != self.byteStreams.end() && !it->second.bytes.empty()) {
			(void)self.core.writeStdout(it->second.bytes);
			self.core.flushStdout();
			it->second.bytes.clear();
		}
	}, true);
	registerWithAliases(imports, "wasi:cli/stdout", "stdout", cliOut);

	auto cliErr = std::make_shared<WASM::ComponentInstanceValue>();
	cliErr->functions["write-via-stream"] = makeFn([&self](auto args, auto) {
		if (!self.core.hasTerminalSink()) return;
		const auto it = self.byteStreams.find(handleOf(args[0]));
		if (it != self.byteStreams.end() && !it->second.bytes.empty()) {
			(void)self.core.writeStderr(it->second.bytes);
			self.core.flushStderr();
			it->second.bytes.clear();
		}
	}, true);
	registerWithAliases(imports, "wasi:cli/stderr", "stderr", cliErr);

	auto termIn = std::make_shared<WASM::ComponentInstanceValue>();
	termIn->types["terminal-input"] = termInType;
	termIn->resourceDrops[termInType.value] = [&self](std::uint32_t h) { self.terminals.erase(h); };
	registerWithAliases(imports, "wasi:cli/terminal-input", "terminal-input", termIn);

	auto termOut = std::make_shared<WASM::ComponentInstanceValue>();
	termOut->types["terminal-output"] = termOutType;
	termOut->resourceDrops[termOutType.value] = [&self](std::uint32_t h) { self.terminals.erase(h); };
	registerWithAliases(imports, "wasi:cli/terminal-output", "terminal-output", termOut);

	auto termStdin = std::make_shared<WASM::ComponentInstanceValue>();
	termStdin->functions["get-terminal-stdin"] = makeFn([&self](auto, auto out) {
		if (!self.core.isStdinTty()) { out[0] = makeNone(); return; }
		const std::uint32_t h = self.alloc(); self.terminals[h] = 0; out[0] = makeSome(makeOwn(h));
	});
	registerWithAliases(imports, "wasi:cli/terminal-stdin", "terminal-stdin", termStdin);

	auto termStdout = std::make_shared<WASM::ComponentInstanceValue>();
	termStdout->functions["get-terminal-stdout"] = makeFn([&self](auto, auto out) {
		if (!self.core.isStdoutTty()) { out[0] = makeNone(); return; }
		const std::uint32_t h = self.alloc(); self.terminals[h] = 1; out[0] = makeSome(makeOwn(h));
	});
	registerWithAliases(imports, "wasi:cli/terminal-stdout", "terminal-stdout", termStdout);

	auto termStderr = std::make_shared<WASM::ComponentInstanceValue>();
	termStderr->functions["get-terminal-stderr"] = makeFn([&self](auto, auto out) {
		if (!self.core.isStderrTty()) { out[0] = makeNone(); return; }
		const std::uint32_t h = self.alloc(); self.terminals[h] = 2; out[0] = makeSome(makeOwn(h));
	});
	registerWithAliases(imports, "wasi:cli/terminal-stderr", "terminal-stderr", termStderr);

	// 4. wasi:filesystem/{types, preopens}@0.3.0
	auto fsTypes = std::make_shared<WASM::ComponentInstanceValue>();
	fsTypes->types["descriptor"] = descriptorType;
	fsTypes->resourceDrops[descriptorType.value] = [&self](std::uint32_t h) {
		auto it = self.descriptors.find(h);
		if (it != self.descriptors.end()) {
			if (it->second) (void)self.core.closeFile(*it->second);
			self.descriptors.erase(it);
		}
	};
	const auto getDesc = [&self](const CV& v) -> std::shared_ptr<WasiOpenFile> {
		auto it = self.descriptors.find(handleOf(v));
		return it != self.descriptors.end() ? it->second : nullptr;
	};
	fsTypes->functions["[method]descriptor.read-via-stream"] = makeFn([&self, getDesc](auto args, auto out) {
		auto f = getDesc(args[0]);
		if (!f) {
			out[0] = makeTuple({
				makeStream(self.makeByteStream({}, true)),
				makeFuture(self.makeFuture(makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(WasiError::BadDescriptor)))))
			});
			return;
		}
		std::vector<std::byte> all;
		std::uint64_t off = args[1].u64;
		std::array<std::byte, 4096> chunk {};
		WasiError err = WasiError::Success;
		for (;;) {
			const auto r = self.core.preadFile(*f, chunk, off);
			if (!r.ok()) { err = r.error; break; }
			if (r.value == 0) break;
			all.insert(all.end(), chunk.begin(), chunk.begin() + static_cast<std::ptrdiff_t>(r.value));
			off += r.value;
		}
		const CV status = (err == WasiError::Success) ? makeOk() : makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(err)));
		out[0] = makeTuple({ makeStream(self.makeByteStream(all, true)), makeFuture(self.makeFuture(status)) });
	});
	fsTypes->functions["[method]descriptor.write-via-stream"] = makeFn([&self, getDesc](auto args, auto out) {
		auto f = getDesc(args[0]);
		if (!f) { out[0] = makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(WasiError::BadDescriptor))); return; }
		auto sit = self.byteStreams.find(handleOf(args[1]));
		if (sit == self.byteStreams.end()) { out[0] = makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(WasiError::Invalid))); return; }
		const auto r = self.core.pwriteFile(*f, sit->second.bytes, args[2].u64);
		if (!r.ok()) { out[0] = makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(r.error))); return; }
		const auto fl = self.core.flushFile(*f);
		out[0] = fl.ok() ? makeOk() : makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(fl.error)));
	}, true);
	fsTypes->functions["[method]descriptor.append-via-stream"] = makeFn([&self, getDesc](auto args, auto out) {
		auto f = getDesc(args[0]);
		if (!f) { out[0] = makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(WasiError::BadDescriptor))); return; }
		auto sit = self.byteStreams.find(handleOf(args[1]));
		if (sit == self.byteStreams.end()) { out[0] = makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(WasiError::Invalid))); return; }
		f->append = true;
		const auto r = self.core.writeFile(*f, sit->second.bytes);
		if (!r.ok()) { out[0] = makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(r.error))); return; }
		const auto fl = self.core.flushFile(*f);
		out[0] = fl.ok() ? makeOk() : makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(fl.error)));
	}, true);
	fsTypes->functions["[method]descriptor.read-directory"] = makeFn([&self, getDesc](auto args, auto out) {
		auto f = getDesc(args[0]);
		if (!f) {
			const std::uint32_t sh = self.alloc();
			self.dirStreams.emplace(sh, Impl::DirStream { {}, true });
			out[0] = makeTuple({
				makeStream(sh),
				makeFuture(self.makeFuture(makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(WasiError::BadDescriptor)))))
			});
			return;
		}
		const auto r = self.core.readDirectory(*f);
		const std::uint32_t sh = self.alloc();
		self.dirStreams.emplace(sh, Impl::DirStream { r.ok() ? r.value : std::vector<WasiDirEntry> {}, true });
		const CV status = r.ok() ? makeOk() : makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(r.error)));
		out[0] = makeTuple({ makeStream(sh), makeFuture(self.makeFuture(status)) });
	});
	const auto doSync = [&self, getDesc](std::span<const CV> args, std::span<CV> out) {
		auto f = getDesc(args[0]);
		if (!f) { out[0] = makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(WasiError::BadDescriptor))); return; }
		const auto st = self.core.flushFile(*f);
		out[0] = st.ok() ? makeOk() : makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(st.error)));
	};
	fsTypes->functions["[method]descriptor.sync-data"] = makeFn(doSync, true);
	fsTypes->functions["[method]descriptor.sync"] = makeFn(doSync, true);
	fsTypes->functions["[method]descriptor.get-flags"] = makeFn([getDesc](auto args, auto out) {
		auto f = getDesc(args[0]);
		if (!f) { out[0] = makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(WasiError::BadDescriptor))); return; }
		out[0] = makeOk(makeFlags({ f->readable, f->writable, false, false, false, f->isDirectory && f->writable }));
	}, true);
	fsTypes->functions["[method]descriptor.get-type"] = makeFn([&self, getDesc](auto args, auto out) {
		auto f = getDesc(args[0]);
		if (!f) { out[0] = makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(WasiError::BadDescriptor))); return; }
		const auto st = self.core.statFile(*f);
		out[0] = st.ok() ? makeOk(makeEnum(descriptorTypeOf(st.value.type)))
						 : makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(st.error)));
	}, true);
	fsTypes->functions["[method]descriptor.set-size"] = makeFn([&self, getDesc](auto args, auto out) {
		auto f = getDesc(args[0]);
		if (!f) { out[0] = makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(WasiError::BadDescriptor))); return; }
		const auto st = self.core.setFileSize(*f, args[1].u64);
		out[0] = st.ok() ? makeOk() : makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(st.error)));
	}, true);
	fsTypes->functions["[method]descriptor.create-directory-at"] = makeFn([&self, getDesc](auto args, auto out) {
		auto f = getDesc(args[0]);
		if (!f) { out[0] = makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(WasiError::BadDescriptor))); return; }
		const auto st = self.core.createDirectoryAt(*f, args[1].string);
		out[0] = st.ok() ? makeOk() : makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(st.error)));
	}, true);
	fsTypes->functions["[method]descriptor.stat"] = makeFn([&self, getDesc](auto args, auto out) {
		auto f = getDesc(args[0]);
		if (!f) { out[0] = makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(WasiError::BadDescriptor))); return; }
		const auto st = self.core.statFile(*f);
		out[0] = st.ok() ? makeOk(makeDescriptorStat(st.value))
						 : makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(st.error)));
	}, true);
	fsTypes->functions["[method]descriptor.stat-at"] = makeFn([&self, getDesc](auto args, auto out) {
		auto f = getDesc(args[0]);
		if (!f) { out[0] = makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(WasiError::BadDescriptor))); return; }
		const auto st = self.core.statAt(*f, args[2].string);
		out[0] = st.ok() ? makeOk(makeDescriptorStat(st.value))
						 : makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(st.error)));
	}, true);
	fsTypes->functions["[method]descriptor.open-at"] = makeFn([&self, getDesc](auto args, auto out) {
		auto f = getDesc(args[0]);
		if (!f) { out[0] = makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(WasiError::BadDescriptor))); return; }
		WasiOpenOptions opts;
		opts.create = flagBit(args[3], 0) != 0;
		opts.directory = flagBit(args[3], 1) != 0;
		opts.exclusive = flagBit(args[3], 2) != 0;
		opts.truncate = flagBit(args[3], 3) != 0;
		opts.read = flagBit(args[4], 0) != 0;
		opts.write = flagBit(args[4], 1) != 0;
		const auto res = self.core.openFile(*f, args[2].string, opts);
		if (!res.ok()) { out[0] = makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(res.error))); return; }
		const std::uint32_t h = self.alloc();
		self.descriptors.emplace(h, res.value);
		out[0] = makeOk(makeOwn(h));
	}, true);
	fsTypes->functions["[method]descriptor.remove-directory-at"] = makeFn([&self, getDesc](auto args, auto out) {
		auto f = getDesc(args[0]);
		if (!f) { out[0] = makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(WasiError::BadDescriptor))); return; }
		const auto st = self.core.removeDirectoryAt(*f, args[1].string);
		out[0] = st.ok() ? makeOk() : makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(st.error)));
	}, true);
	fsTypes->functions["[method]descriptor.rename-at"] = makeFn([&self, getDesc](auto args, auto out) {
		auto oldD = getDesc(args[0]);
		auto newD = getDesc(args[2]);
		if (!oldD || !newD) { out[0] = makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(WasiError::BadDescriptor))); return; }
		const auto st = self.core.renameAt(*oldD, args[1].string, *newD, args[3].string);
		out[0] = st.ok() ? makeOk() : makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(st.error)));
	}, true);
	fsTypes->functions["[method]descriptor.unlink-file-at"] = makeFn([&self, getDesc](auto args, auto out) {
		auto f = getDesc(args[0]);
		if (!f) { out[0] = makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(WasiError::BadDescriptor))); return; }
		const auto st = self.core.unlinkFileAt(*f, args[1].string);
		out[0] = st.ok() ? makeOk() : makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(st.error)));
	}, true);
	fsTypes->functions["[method]descriptor.is-same-object"] = makeFn([getDesc](auto args, auto out) {
		auto a = getDesc(args[0]); auto b = getDesc(args[1]);
		out[0] = makeBool(a && b && a->physFsPath == b->physFsPath);
	}, true);
	fsTypes->functions["[method]descriptor.metadata-hash"] = makeFn([getDesc](auto args, auto out) {
		auto f = getDesc(args[0]);
		if (!f) { out[0] = makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(WasiError::BadDescriptor))); return; }
		out[0] = makeOk(makeRecord({ makeU64(WasiHostCore::pathInode(f->physFsPath)), makeU64(0) }));
	}, true);
	registerWithAliases(imports, "wasi:filesystem/types", "filesystem-types", fsTypes);

	auto fsPreopens = std::make_shared<WASM::ComponentInstanceValue>();
	fsPreopens->functions["get-directories"] = makeFn([&self](auto, auto out) {
		std::vector<CV> list;
		for (std::size_t i = 0; i < self.core.preopens().size(); ++i) {
			const auto opened = self.core.openPreopen(i);
			if (!opened.ok()) continue;
			const std::uint32_t h = self.alloc();
			self.descriptors.emplace(h, opened.value);
			list.push_back(makeTuple({ makeOwn(h), makeString(self.core.preopens()[i].guestPath) }));
		}
		out[0] = makeList(std::move(list));
	});
	registerWithAliases(imports, "wasi:filesystem/preopens", "preopens", fsPreopens);

	// 5. wasi:sockets/{types, ip-name-lookup}@0.3.0
	auto sockTypes = std::make_shared<WASM::ComponentInstanceValue>();
	sockTypes->types["tcp-socket"] = tcpSocketType;
	sockTypes->types["udp-socket"] = udpSocketType;
	sockTypes->resourceDrops[tcpSocketType.value] = [&self](std::uint32_t h) {
		auto it = self.tcpSockets.find(h);
		if (it != self.tcpSockets.end()) {
			if (it->second) self.core.closeSocket(*it->second);
			self.tcpSockets.erase(it);
		}
	};
	sockTypes->resourceDrops[udpSocketType.value] = [&self](std::uint32_t h) {
		auto it = self.udpSockets.find(h);
		if (it != self.udpSockets.end()) {
			if (it->second) self.core.closeSocket(*it->second);
			self.udpSockets.erase(it);
		}
	};
	const auto getTcp = [&self](const CV& v) -> std::shared_ptr<WasiOpenSocket> {
		auto it = self.tcpSockets.find(handleOf(v)); return it != self.tcpSockets.end() ? it->second : nullptr;
	};
	const auto getUdp = [&self](const CV& v) -> std::shared_ptr<WasiOpenSocket> {
		auto it = self.udpSockets.find(handleOf(v)); return it != self.udpSockets.end() ? it->second : nullptr;
	};
	sockTypes->functions["[static]tcp-socket.create"] = makeFn([&self](auto args, auto out) {
		const auto fam = args[0].discriminant == 1 ? Euph::Io::AddressFamily::IPV6 : Euph::Io::AddressFamily::IPV4;
		const auto r = self.core.createSocket(fam, Euph::Io::SocketType::TCP);
		if (!r.ok()) { out[0] = makeErr(makeEnum(p3SocketError(r.error))); return; }
		const std::uint32_t h = self.alloc(); self.tcpSockets.emplace(h, r.value); out[0] = makeOk(makeOwn(h));
	});
	sockTypes->functions["[method]tcp-socket.bind"] = makeFn([&self, getTcp](auto args, auto out) {
		auto s = getTcp(args[0]); auto ep = ipSocketAddressToEndpoint(args[1]);
		if (!s || !ep) { out[0] = makeErr(makeEnum(p3SocketError(WasiError::Invalid))); return; }
		const auto st = self.core.bindSocket(*s, *ep);
		out[0] = st.ok() ? makeOk() : makeErr(makeEnum(p3SocketError(st.error)));
	});
	sockTypes->functions["[method]tcp-socket.connect"] = makeFn([&self, getTcp](auto args, auto out) {
		auto s = getTcp(args[0]); auto ep = ipSocketAddressToEndpoint(args[1]);
		if (!s || !ep) { out[0] = makeErr(makeEnum(p3SocketError(WasiError::Invalid))); return; }
		const auto st = self.core.connectSocket(*s, *ep);
		out[0] = st.ok() ? makeOk() : makeErr(makeEnum(p3SocketError(st.error)));
	}, true);
	sockTypes->functions["[method]tcp-socket.listen"] = makeFn([&self, getTcp](auto args, auto out) {
		auto s = getTcp(args[0]);
		if (!s) { out[0] = makeErr(makeEnum(p3SocketError(WasiError::Invalid))); return; }
		const auto st = self.core.listenSocket(*s);
		if (!st.ok()) { out[0] = makeErr(makeEnum(p3SocketError(st.error))); return; }
		out[0] = makeOk(makeStream(self.makeByteStream({}, true)));
	});
	sockTypes->functions["[method]tcp-socket.send"] = makeFn([&self, getTcp](auto args, auto out) {
		auto s = getTcp(args[0]);
		auto sit = self.byteStreams.find(handleOf(args[1]));
		if (!s || sit == self.byteStreams.end()) { out[0] = makeErr(makeEnum(p3SocketError(WasiError::Invalid))); return; }
		const auto r = self.core.sendSocket(*s, sit->second.bytes);
		out[0] = r.ok() ? makeOk() : makeErr(makeEnum(p3SocketError(r.error)));
	}, true);
	sockTypes->functions["[method]tcp-socket.receive"] = makeFn([&self, getTcp](auto args, auto out) {
		auto s = getTcp(args[0]);
		if (!s) {
			out[0] = makeTuple({ makeStream(self.makeByteStream({}, true)), makeFuture(self.makeFuture(makeErr(makeEnum(p3SocketError(WasiError::Invalid))))) });
			return;
		}
		std::vector<std::byte> buf(65536);
		const auto r = self.core.recvSocket(*s, buf);
		buf.resize(r.ok() ? r.value : 0);
		out[0] = makeTuple({ makeStream(self.makeByteStream(buf, true)), makeFuture(self.makeFuture(r.ok() ? makeOk() : makeErr(makeEnum(p3SocketError(r.error))))) });
	});
	sockTypes->functions["[method]tcp-socket.shutdown"] = makeFn([&self, getTcp](auto args, auto out) {
		auto s = getTcp(args[0]);
		if (!s) { out[0] = makeErr(makeEnum(p3SocketError(WasiError::Invalid))); return; }
		const bool rd = args[1].discriminant == 0 || args[1].discriminant == 2;
		const bool wr = args[1].discriminant == 1 || args[1].discriminant == 2;
		const auto st = self.core.shutdownSocket(*s, rd, wr);
		out[0] = st.ok() ? makeOk() : makeErr(makeEnum(p3SocketError(st.error)));
	});
	sockTypes->functions["[method]tcp-socket.get-local-address"] = makeFn([getTcp](auto args, auto out) {
		auto s = getTcp(args[0]);
		if (!s || !s->boundEndpoint) { out[0] = makeErr(makeEnum(p3SocketError(WasiError::Invalid))); return; }
		out[0] = makeOk(endpointToIpSocketAddress(*s->boundEndpoint));
	});
	sockTypes->functions["[method]tcp-socket.get-remote-address"] = makeFn([getTcp](auto args, auto out) {
		auto s = getTcp(args[0]);
		if (!s || !s->remoteEndpoint) { out[0] = makeErr(makeEnum(p3SocketError(WasiError::Invalid))); return; }
		out[0] = makeOk(endpointToIpSocketAddress(*s->remoteEndpoint));
	});
	sockTypes->functions["[method]tcp-socket.get-is-listening"] = makeFn([getTcp](auto args, auto out) {
		auto s = getTcp(args[0]); out[0] = makeBool(s && s->listening);
	});
	sockTypes->functions["[method]tcp-socket.get-address-family"] = makeFn([getTcp](auto args, auto out) {
		auto s = getTcp(args[0]); out[0] = makeEnum((s && s->family == Euph::Io::AddressFamily::IPV6) ? 1u : 0u);
	});

	sockTypes->functions["[static]udp-socket.create"] = makeFn([&self](auto args, auto out) {
		const auto fam = args[0].discriminant == 1 ? Euph::Io::AddressFamily::IPV6 : Euph::Io::AddressFamily::IPV4;
		const auto r = self.core.createSocket(fam, Euph::Io::SocketType::UDP);
		if (!r.ok()) { out[0] = makeErr(makeEnum(p3SocketError(r.error))); return; }
		const std::uint32_t h = self.alloc(); self.udpSockets.emplace(h, r.value); out[0] = makeOk(makeOwn(h));
	});
	sockTypes->functions["[method]udp-socket.bind"] = makeFn([&self, getUdp](auto args, auto out) {
		auto s = getUdp(args[0]); auto ep = ipSocketAddressToEndpoint(args[1]);
		if (!s || !ep) { out[0] = makeErr(makeEnum(p3SocketError(WasiError::Invalid))); return; }
		const auto st = self.core.bindSocket(*s, *ep);
		out[0] = st.ok() ? makeOk() : makeErr(makeEnum(p3SocketError(st.error)));
	});
	sockTypes->functions["[method]udp-socket.connect"] = makeFn([&self, getUdp](auto args, auto out) {
		auto s = getUdp(args[0]); auto ep = ipSocketAddressToEndpoint(args[1]);
		if (!s || !ep) { out[0] = makeErr(makeEnum(p3SocketError(WasiError::Invalid))); return; }
		const auto st = self.core.connectSocket(*s, *ep);
		out[0] = st.ok() ? makeOk() : makeErr(makeEnum(p3SocketError(st.error)));
	});
	sockTypes->functions["[method]udp-socket.send"] = makeFn([&self, getUdp](auto args, auto out) {
		auto s = getUdp(args[0]);
		if (!s) { out[0] = makeErr(makeEnum(p3SocketError(WasiError::Invalid))); return; }
		const auto data = extractByteList(args[1]);
		std::optional<Elv::Net::Endpoint> to = s->remoteEndpoint;
		if (args[2].hasValue && !args[2].elements.empty()) to = ipSocketAddressToEndpoint(args[2].elements[0]);
		if (!to) { out[0] = makeErr(makeEnum(p3SocketError(WasiError::Invalid))); return; }
		const auto st = self.core.sendDatagram(*s, *to, data);
		out[0] = st.ok() ? makeOk() : makeErr(makeEnum(p3SocketError(st.error)));
	}, true);
	sockTypes->functions["[method]udp-socket.receive"] = makeFn([&self, getUdp](auto args, auto out) {
		auto s = getUdp(args[0]);
		if (!s) { out[0] = makeErr(makeEnum(p3SocketError(WasiError::Invalid))); return; }
		const auto r = self.core.recvDatagram(*s, 65536);
		if (!r.ok()) { out[0] = makeErr(makeEnum(p3SocketError(r.error))); return; }
		out[0] = makeOk(makeTuple({ makeByteList(r.value.first), endpointToIpSocketAddress(r.value.second) }));
	}, true);
	sockTypes->functions["[method]udp-socket.get-local-address"] = makeFn([getUdp](auto args, auto out) {
		auto s = getUdp(args[0]);
		if (!s || !s->boundEndpoint) { out[0] = makeErr(makeEnum(p3SocketError(WasiError::Invalid))); return; }
		out[0] = makeOk(endpointToIpSocketAddress(*s->boundEndpoint));
	});
	sockTypes->functions["[method]udp-socket.get-remote-address"] = makeFn([getUdp](auto args, auto out) {
		auto s = getUdp(args[0]);
		if (!s || !s->remoteEndpoint) { out[0] = makeErr(makeEnum(p3SocketError(WasiError::Invalid))); return; }
		out[0] = makeOk(endpointToIpSocketAddress(*s->remoteEndpoint));
	});
	sockTypes->functions["[method]udp-socket.get-address-family"] = makeFn([getUdp](auto args, auto out) {
		auto s = getUdp(args[0]); out[0] = makeEnum((s && s->family == Euph::Io::AddressFamily::IPV6) ? 1u : 0u);
	});
	registerWithAliases(imports, "wasi:sockets/types", "sockets-types", sockTypes);

	auto dnsMod = std::make_shared<WASM::ComponentInstanceValue>();
	dnsMod->functions["resolve-addresses"] = makeFn([&self](auto args, auto out) {
		const auto r = self.core.resolveAddresses(args[0].string);
		if (!r.ok()) { out[0] = makeErr(makeEnum(p3SocketError(r.error))); return; }
		std::vector<CV> addrs;
		for (const auto& ep : r.value) addrs.push_back(endpointToIpAddress(ep));
		out[0] = makeOk(makeList(std::move(addrs)));
	}, true);
	registerWithAliases(imports, "wasi:sockets/ip-name-lookup", "ip-name-lookup", dnsMod);

	// 6. wasi:http/{types, client}@0.3.0
	auto httpTypes = std::make_shared<WASM::ComponentInstanceValue>();
	httpTypes->types["fields"] = fieldsType;
	httpTypes->types["request-options"] = reqOptsType;
	httpTypes->types["request"] = requestType;
	httpTypes->types["response"] = responseType;
	httpTypes->resourceDrops[fieldsType.value] = [&self](std::uint32_t h) { self.fields.erase(h); };
	httpTypes->resourceDrops[reqOptsType.value] = [&self](std::uint32_t h) { self.requestOptions.erase(h); };
	httpTypes->resourceDrops[requestType.value] = [&self](std::uint32_t h) { self.requests.erase(h); };
	httpTypes->resourceDrops[responseType.value] = [&self](std::uint32_t h) { self.responses.erase(h); };

	httpTypes->functions["[constructor]fields"] = makeFn([&self](auto, auto out) {
		const std::uint32_t h = self.alloc(); self.fields[h] = {}; out[0] = makeOwn(h);
	});
	httpTypes->functions["[method]fields.get"] = makeFn([&self](auto args, auto out) {
		std::vector<CV> vals;
		auto it = self.fields.find(handleOf(args[0]));
		if (it != self.fields.end()) {
			for (const auto& [k, v] : it->second.entries) if (k == args[1].string) vals.push_back(makeByteList(v));
		}
		out[0] = makeList(std::move(vals));
	});
	httpTypes->functions["[method]fields.has"] = makeFn([&self](auto args, auto out) {
		auto it = self.fields.find(handleOf(args[0]));
		bool found = false;
		if (it != self.fields.end()) {
			for (const auto& [k, v] : it->second.entries) { (void)v; if (k == args[1].string) { found = true; break; } }
		}
		out[0] = makeBool(found);
	});
	httpTypes->functions["[method]fields.set"] = makeFn([&self](auto args, auto out) {
		auto it = self.fields.find(handleOf(args[0]));
		if (it != self.fields.end()) {
			auto& e = it->second.entries;
			e.erase(std::remove_if(e.begin(), e.end(), [&](const auto& p) { return p.first == args[1].string; }), e.end());
			for (const CV& v : args[2].elements) e.emplace_back(args[1].string, extractByteList(v));
		}
		out[0] = makeOk();
	});
	httpTypes->functions["[method]fields.delete"] = makeFn([&self](auto args, auto out) {
		auto it = self.fields.find(handleOf(args[0]));
		if (it != self.fields.end()) {
			auto& e = it->second.entries;
			e.erase(std::remove_if(e.begin(), e.end(), [&](const auto& p) { return p.first == args[1].string; }), e.end());
		}
		out[0] = makeOk();
	});
	httpTypes->functions["[method]fields.append"] = makeFn([&self](auto args, auto out) {
		auto it = self.fields.find(handleOf(args[0]));
		if (it != self.fields.end()) it->second.entries.emplace_back(args[1].string, extractByteList(args[2]));
		out[0] = makeOk();
	});
	httpTypes->functions["[method]fields.entries"] = makeFn([&self](auto args, auto out) {
		std::vector<CV> list;
		auto it = self.fields.find(handleOf(args[0]));
		if (it != self.fields.end()) {
			for (const auto& [k, v] : it->second.entries) list.push_back(makeTuple({ makeString(k), makeByteList(v) }));
		}
		out[0] = makeList(std::move(list));
	});
	httpTypes->functions["[method]fields.clone"] = makeFn([&self](auto args, auto out) {
		const std::uint32_t h = self.alloc();
		auto it = self.fields.find(handleOf(args[0]));
		self.fields[h] = it != self.fields.end() ? it->second : Impl::FieldsState {};
		out[0] = makeOwn(h);
	});
	httpTypes->functions["[constructor]request-options"] = makeFn([&self](auto, auto out) {
		const std::uint32_t h = self.alloc(); self.requestOptions[h] = {}; out[0] = makeOwn(h);
	});
	httpTypes->functions["[method]request-options.get-connect-timeout"] = makeFn([&self](auto args, auto out) {
		auto it = self.requestOptions.find(handleOf(args[0]));
		out[0] = (it != self.requestOptions.end() && it->second.connectTimeoutNs) ? makeSome(makeU64(*it->second.connectTimeoutNs)) : makeNone();
	});
	httpTypes->functions["[method]request-options.set-connect-timeout"] = makeFn([&self](auto args, auto out) {
		auto it = self.requestOptions.find(handleOf(args[0]));
		if (it != self.requestOptions.end())
			it->second.connectTimeoutNs = args[1].hasValue && !args[1].elements.empty() ? std::optional<std::uint64_t>(args[1].elements[0].u64) : std::nullopt;
		out[0] = makeOk();
	});
	httpTypes->functions["[method]request-options.get-first-byte-timeout"] = makeFn([&self](auto args, auto out) {
		auto it = self.requestOptions.find(handleOf(args[0]));
		out[0] = (it != self.requestOptions.end() && it->second.firstByteTimeoutNs) ? makeSome(makeU64(*it->second.firstByteTimeoutNs)) : makeNone();
	});
	httpTypes->functions["[method]request-options.set-first-byte-timeout"] = makeFn([&self](auto args, auto out) {
		auto it = self.requestOptions.find(handleOf(args[0]));
		if (it != self.requestOptions.end())
			it->second.firstByteTimeoutNs = args[1].hasValue && !args[1].elements.empty() ? std::optional<std::uint64_t>(args[1].elements[0].u64) : std::nullopt;
		out[0] = makeOk();
	});
	httpTypes->functions["[method]request-options.get-between-bytes-timeout"] = makeFn([&self](auto args, auto out) {
		auto it = self.requestOptions.find(handleOf(args[0]));
		out[0] = (it != self.requestOptions.end() && it->second.betweenBytesTimeoutNs) ? makeSome(makeU64(*it->second.betweenBytesTimeoutNs)) : makeNone();
	});
	httpTypes->functions["[method]request-options.set-between-bytes-timeout"] = makeFn([&self](auto args, auto out) {
		auto it = self.requestOptions.find(handleOf(args[0]));
		if (it != self.requestOptions.end())
			it->second.betweenBytesTimeoutNs = args[1].hasValue && !args[1].elements.empty() ? std::optional<std::uint64_t>(args[1].elements[0].u64) : std::nullopt;
		out[0] = makeOk();
	});
	httpTypes->functions["[static]request.new"] = makeFn([&self](auto args, auto out) {
		Impl::RequestState req;
		req.headersHandle = handleOf(args[0]);
		if (args[1].hasValue && !args[1].elements.empty()) {
			req.hasBody = true;
			req.bodyStreamHandle = handleOf(args[1].elements[0]);
		}
		req.trailersFuture = handleOf(args[2]);
		if (args[3].hasValue && !args[3].elements.empty()) {
			req.optionsHandle = handleOf(args[3].elements[0]);
		}
		const std::uint32_t rh = self.alloc();
		self.requests.emplace(rh, std::move(req));
		out[0] = makeTuple({ makeOwn(rh), makeFuture(self.makeFuture(makeOk())) });
	});
	httpTypes->functions["[method]request.get-method"] = makeFn([&self](auto args, auto out) {
		auto it = self.requests.find(handleOf(args[0]));
		out[0] = makeVariant(0);
		if (it != self.requests.end()) {
			if (it->second.method == "POST") out[0] = makeVariant(2);
			else if (it->second.method == "PUT") out[0] = makeVariant(3);
			else if (it->second.method == "DELETE") out[0] = makeVariant(4);
			else if (it->second.method != "GET") out[0] = makeVariant(9, makeString(it->second.method));
		}
	});
	httpTypes->functions["[method]request.set-method"] = makeFn([&self](auto args, auto out) {
		auto it = self.requests.find(handleOf(args[0]));
		if (it == self.requests.end()) { out[0] = makeErr(); return; }
		it->second.method = httpMethodString(args[1]);
		out[0] = makeOk();
	});
	httpTypes->functions["[method]request.get-path-with-query"] = makeFn([&self](auto args, auto out) {
		auto it = self.requests.find(handleOf(args[0]));
		out[0] = it != self.requests.end() ? makeSome(makeString(it->second.pathWithQuery)) : makeNone();
	});
	httpTypes->functions["[method]request.set-path-with-query"] = makeFn([&self](auto args, auto out) {
		auto it = self.requests.find(handleOf(args[0]));
		if (it == self.requests.end()) { out[0] = makeErr(); return; }
		it->second.pathWithQuery = (args[1].hasValue && !args[1].elements.empty()) ? args[1].elements[0].string : "/";
		out[0] = makeOk();
	});
	httpTypes->functions["[method]request.get-scheme"] = makeFn([&self](auto args, auto out) {
		auto it = self.requests.find(handleOf(args[0]));
		if (it == self.requests.end()) { out[0] = makeNone(); return; }
		out[0] = makeSome(it->second.scheme == "https" ? makeVariant(1) : makeVariant(0));
	});
	httpTypes->functions["[method]request.set-scheme"] = makeFn([&self](auto args, auto out) {
		auto it = self.requests.find(handleOf(args[0]));
		if (it == self.requests.end()) { out[0] = makeErr(); return; }
		it->second.scheme = (args[1].hasValue && !args[1].elements.empty()) ? httpSchemeString(args[1].elements[0]) : "http";
		out[0] = makeOk();
	});
	httpTypes->functions["[method]request.get-authority"] = makeFn([&self](auto args, auto out) {
		auto it = self.requests.find(handleOf(args[0]));
		out[0] = (it != self.requests.end() && !it->second.authority.empty()) ? makeSome(makeString(it->second.authority)) : makeNone();
	});
	httpTypes->functions["[method]request.set-authority"] = makeFn([&self](auto args, auto out) {
		auto it = self.requests.find(handleOf(args[0]));
		if (it == self.requests.end()) { out[0] = makeErr(); return; }
		it->second.authority = (args[1].hasValue && !args[1].elements.empty()) ? args[1].elements[0].string : "";
		out[0] = makeOk();
	});
	httpTypes->functions["[method]request.get-options"] = makeFn([&self](auto args, auto out) {
		auto it = self.requests.find(handleOf(args[0]));
		out[0] = (it != self.requests.end() && it->second.optionsHandle) ? makeSome(makeOwn(*it->second.optionsHandle)) : makeNone();
	});
	httpTypes->functions["[method]request.get-headers"] = makeFn([&self](auto args, auto out) {
		auto it = self.requests.find(handleOf(args[0]));
		out[0] = makeOwn(it != self.requests.end() ? it->second.headersHandle : 0u);
	});
	httpTypes->functions["[static]response.new"] = makeFn([&self](auto args, auto out) {
		Impl::ResponseState resp;
		resp.headersHandle = handleOf(args[0]);
		if (args[1].hasValue && !args[1].elements.empty()) {
			resp.hasBody = true;
			resp.bodyStreamHandle = handleOf(args[1].elements[0]);
		}
		resp.trailersFuture = handleOf(args[2]);
		const std::uint32_t rh = self.alloc();
		self.responses.emplace(rh, std::move(resp));
		out[0] = makeTuple({ makeOwn(rh), makeFuture(self.makeFuture(makeOk())) });
	});
	httpTypes->functions["[method]response.get-status-code"] = makeFn([&self](auto args, auto out) {
		auto it = self.responses.find(handleOf(args[0]));
		out[0] = makeU16(it != self.responses.end() ? it->second.status : 0);
	});
	httpTypes->functions["[method]response.set-status-code"] = makeFn([&self](auto args, auto out) {
		auto it = self.responses.find(handleOf(args[0]));
		if (it == self.responses.end()) { out[0] = makeErr(); return; }
		it->second.status = static_cast<std::uint16_t>(args[1].u64);
		out[0] = makeOk();
	});
	httpTypes->functions["[method]response.get-headers"] = makeFn([&self](auto args, auto out) {
		auto it = self.responses.find(handleOf(args[0]));
		out[0] = makeOwn(it != self.responses.end() ? it->second.headersHandle : 0u);
	});
	httpTypes->functions["[static]response.consume-body"] = makeFn([&self](auto args, auto out) {
		auto it = self.responses.find(handleOf(args[0]));
		if (it == self.responses.end()) {
			out[0] = makeTuple({ makeStream(self.makeByteStream({}, true)), makeFuture(self.makeFuture(makeOk(makeNone()))) });
			return;
		}
		out[0] = makeTuple({
			makeStream(it->second.hasBody ? it->second.bodyStreamHandle : self.makeByteStream({}, true)),
			makeFuture(self.makeFuture(makeOk(makeNone())))
		});
	});
	registerWithAliases(imports, "wasi:http/types", "http-types", httpTypes);

	auto httpClient = std::make_shared<WASM::ComponentInstanceValue>();
	httpClient->functions["send"] = makeFn([&self](auto args, auto out) {
		auto it = self.requests.find(handleOf(args[0]));
		if (it == self.requests.end()) {
			out[0] = makeErr(makeVariant(7, makeSome(makeString("unknown request"))));
			return;
		}
		WasiHttpRequest req;
		req.method = it->second.method;
		req.scheme = it->second.scheme;
		req.authority = it->second.authority;
		req.pathWithQuery = it->second.pathWithQuery;
		if (it->second.hasBody) {
			if (auto sit = self.byteStreams.find(it->second.bodyStreamHandle); sit != self.byteStreams.end()) {
				req.body = sit->second.bytes;
			}
		}
		if (auto fit = self.fields.find(it->second.headersHandle); fit != self.fields.end()) {
			for (const auto& [k, v] : fit->second.entries) {
				req.headers.emplace_back(k, std::string(reinterpret_cast<const char*>(v.data()), v.size()));
			}
		}
		const WasiHttpResult res = self.core.httpRequest(req);
		if (res.error != WasiError::Success) {
			const std::uint32_t tag = res.error == WasiError::Access ? 6u : (res.error == WasiError::NameUnresolvable ? 0u : 1u);
			std::optional<CV> payload;
			if (tag == 0u) payload = makeSome(makeString(res.errorDetail));
			out[0] = makeErr(makeVariant(tag, payload));
			return;
		}
		const std::uint32_t fh = self.alloc();
		Impl::FieldsState fs;
		for (const auto& [k, v] : res.headers) {
			std::vector<std::byte> vb(v.size());
			if (!v.empty()) std::memcpy(vb.data(), v.data(), v.size());
			fs.entries.emplace_back(k, std::move(vb));
		}
		self.fields.emplace(fh, std::move(fs));
		const std::uint32_t bh = self.makeByteStream(res.body, true);
		const std::uint32_t tf = self.makeFuture(makeOk(makeNone()));
		const std::uint32_t rh = self.alloc();
		self.responses.emplace(rh, Impl::ResponseState { res.status, fh, bh, true, tf });
		out[0] = makeOk(makeOwn(rh));
	}, true);
	registerWithAliases(imports, "wasi:http/client", "client", httpClient);
}

} // namespace Mh::Scripting::Wasm
