#include <Scripting/Wasm/Wasi/WasiPreview2.hpp>

#include "wasi/wasi_preview2_generated.hpp"

#include <Elvavena/Io/ElvEventPoller.hpp>
#include <Euphemy/Platform/EuphEventPollerFactory.hpp>
#include <WasmBase/WasmTypeStore.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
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
CV makeU64(std::uint64_t v) { CV out; out.kind = CV::Kind::U64; out.u64 = v; return out; }
CV makeString(std::string v) { CV out; out.kind = CV::Kind::String; out.string = std::move(v); return out; }
CV makeEnum(std::uint32_t tag) { CV out; out.kind = CV::Kind::Enum; out.discriminant = tag; return out; }
CV makeOwn(std::uint32_t h) { CV out; out.kind = CV::Kind::Own; out.discriminant = h; return out; }
CV makeFlags(std::vector<bool> bits) { CV out; out.kind = CV::Kind::Flags; out.flags = std::move(bits); return out; }
CV makeList(std::vector<CV> elems) { CV out; out.kind = CV::Kind::List; out.elements = std::move(elems); return out; }
CV makeTuple(std::vector<CV> elems) { CV out; out.kind = CV::Kind::Tuple; out.elements = std::move(elems); return out; }
CV makeRecord(std::vector<CV> fields) { CV out; out.kind = CV::Kind::Record; out.elements = std::move(fields); return out; }

CV makeByteList(std::span<const std::byte> bytes)
{
	std::vector<CV> elems;
	elems.reserve(bytes.size());
	for (std::byte b : bytes) {
		elems.push_back(makeU8(static_cast<std::uint8_t>(b)));
	}
	return makeList(std::move(elems));
}

std::vector<std::byte> extractByteList(const CV& v)
{
	std::vector<std::byte> out;
	out.reserve(v.elements.size());
	for (const CV& el : v.elements) {
		out.push_back(static_cast<std::byte>(el.u64 & 0xFFu));
	}
	return out;
}

CV makeNone() { CV out; out.kind = CV::Kind::Option; out.hasValue = false; return out; }
CV makeSome(CV payload)
{
	CV out;
	out.kind = CV::Kind::Option;
	out.hasValue = true;
	out.elements.push_back(std::move(payload));
	return out;
}

CV makeOk() { CV out; out.kind = CV::Kind::Result; out.discriminant = 0; out.hasValue = false; return out; }
CV makeOk(CV payload)
{
	CV out;
	out.kind = CV::Kind::Result;
	out.discriminant = 0;
	out.hasValue = true;
	out.elements.push_back(std::move(payload));
	return out;
}
CV makeErr() { CV out; out.kind = CV::Kind::Result; out.discriminant = 1; out.hasValue = false; return out; }
CV makeErr(CV payload)
{
	CV out;
	out.kind = CV::Kind::Result;
	out.discriminant = 1;
	out.hasValue = true;
	out.elements.push_back(std::move(payload));
	return out;
}

CV makeVariant(std::uint32_t tag, std::optional<CV> payload = std::nullopt)
{
	CV out;
	out.kind = CV::Kind::Variant;
	out.discriminant = tag;
	if (payload) {
		out.hasValue = true;
		out.elements.push_back(std::move(*payload));
	}
	return out;
}

CV makeDatetime(std::uint64_t sec, std::uint32_t ns)
{
	return makeRecord({ makeU64(sec), makeU32(ns) });
}

std::uint64_t flagBit(const CV& v, std::size_t bit) noexcept
{
	if (v.kind == CV::Kind::Flags) {
		if (!v.flags.empty()) {
			return (bit < v.flags.size() && v.flags[bit]) ? 1ull : 0ull;
		}
		return (v.discriminant & (1u << bit)) != 0u ? 1ull : 0ull;
	}
	return (v.u64 & (1ull << bit)) != 0ull ? 1ull : 0ull;
}

std::uint32_t handleOf(const CV& v) noexcept
{
	return v.discriminant != 0u ? v.discriminant : static_cast<std::uint32_t>(v.u64);
}

CV makeStreamErrClosed() { return makeVariant(1); }
CV makeStreamErrFailed(std::uint32_t errHandle) { return makeVariant(0, makeOwn(errHandle)); }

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
		return makeVariant(0, makeRecord({
			makeU16(port),
			makeTuple({ makeU8(a[0]), makeU8(a[1]), makeU8(a[2]), makeU8(a[3]) })
		}));
	}
	std::array<std::uint16_t, 8> w {};
	const auto* in6 = reinterpret_cast<const sockaddr_in6*>(ep.storage.data());
	for (std::size_t i = 0; i < 8; ++i) {
		const auto* bytes = reinterpret_cast<const std::uint8_t*>(&in6->sin6_addr);
		w[i] = static_cast<std::uint16_t>((std::uint16_t(bytes[i * 2]) << 8) | bytes[i * 2 + 1]);
	}
	return makeVariant(1, makeRecord({
		makeU16(port),
		makeU32(0),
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

WASM::ComponentFunction makeFn(
	std::function<void(std::span<const CV>, std::span<CV>)> fn)
{
	WASM::ComponentFunction cf;
	cf.callValues = std::move(fn);
	return cf;
}

void registerWithAliases(WASM::ComponentHostImports& imports,
						 std::string_view canonicalBase,
						 std::string_view preview2Name,
						 const std::shared_ptr<WASM::ComponentInstanceValue>& bag)
{
	static constexpr std::array<std::string_view, 6> kVersions {
		"", "@0.2.0", "@0.2.1", "@0.2.2", "@0.2.3", "@0.2.6"
	};
	WASM::ComponentImport entry;
	entry.kind = WASM::ComponentImport::Kind::Instance;
	entry.instance = bag;
	for (std::string_view ver : kVersions) {
		imports[std::string(canonicalBase) + std::string(ver)] = entry;
	}
	imports["wasi:preview2/" + std::string(preview2Name) + "@0.2.0"] = entry;
}

WASM::TypeId mintResource(WASM::Store& store)
{
	WASM::ComponentResourcePayload payload;
	payload.rep.opcode = WASM::ValueTypeCode::I32;
	payload.abstract = true;
	return store.types().store().addComponentResource(payload);
}

} // namespace

struct WasiPreview2Host::Impl {
	explicit Impl(WasiHostCore& core) : core(core) {}

	WasiHostCore& core;
	std::uint32_t nextHandle = 1;

	struct InputStreamState {
		enum class Kind { Stdin, File, Socket, Memory };
		Kind kind = Kind::Memory;
		std::shared_ptr<WasiOpenFile> file;
		std::shared_ptr<WasiOpenSocket> socket;
		std::uint64_t offset = 0;
		std::vector<std::byte> memory;
		std::size_t cursor = 0;
		bool closed = false;
	};
	struct OutputStreamState {
		enum class Kind { Stdout, Stderr, File, Socket, Memory };
		Kind kind = Kind::Memory;
		std::shared_ptr<WasiOpenFile> file;
		std::shared_ptr<WasiOpenSocket> socket;
		std::uint64_t offset = 0;
		bool append = false;
		std::shared_ptr<std::vector<std::byte>> memory;
		bool closed = false;
	};
	struct PollableState {
		std::function<bool()> isReady;
		std::function<void()> waitReady;
	};
	struct DirStreamState {
		std::vector<WasiDirEntry> entries;
		std::size_t cursor = 0;
	};
	struct ResolveStreamState {
		std::vector<Elv::Net::Endpoint> endpoints;
		std::size_t cursor = 0;
	};
	struct FieldsState {
		std::vector<std::pair<std::string, std::vector<std::byte>>> entries;
	};
	struct RequestState {
		std::uint32_t headersHandle = 0;
		std::string method = "GET";
		std::string scheme = "http";
		std::string authority;
		std::string pathWithQuery = "/";
		std::shared_ptr<std::vector<std::byte>> body = std::make_shared<std::vector<std::byte>>();
		bool bodyTaken = false;
	};
	struct RequestOptionsState {
		std::optional<std::uint64_t> connectTimeoutNs;
		std::optional<std::uint64_t> firstByteTimeoutNs;
		std::optional<std::uint64_t> betweenBytesTimeoutNs;
	};
	struct ResponseState {
		std::uint16_t status = 200;
		std::uint32_t headersHandle = 0;
		std::vector<std::byte> body;
		bool bodyTaken = false;
	};
	struct FutureResponseState {
		WasiHttpResult result;
		bool consumed = false;
	};
	struct FutureTrailersState {
		bool consumed = false;
	};
	struct IncomingDgramState {
		std::shared_ptr<WasiOpenSocket> socket;
	};
	struct OutgoingDgramState {
		std::shared_ptr<WasiOpenSocket> socket;
		std::optional<Elv::Net::Endpoint> remote;
	};

	std::unordered_map<std::uint32_t, std::string> errors;
	std::unordered_map<std::uint32_t, PollableState> pollables;
	std::unordered_map<std::uint32_t, InputStreamState> inStreams;
	std::unordered_map<std::uint32_t, OutputStreamState> outStreams;
	std::unordered_map<std::uint32_t, std::shared_ptr<WasiOpenFile>> descriptors;
	std::unordered_map<std::uint32_t, DirStreamState> dirStreams;
	std::unordered_map<std::uint32_t, bool> networks;
	std::unordered_map<std::uint32_t, std::shared_ptr<WasiOpenSocket>> tcpSockets;
	std::unordered_map<std::uint32_t, std::shared_ptr<WasiOpenSocket>> udpSockets;
	std::unordered_map<std::uint32_t, IncomingDgramState> inDgrams;
	std::unordered_map<std::uint32_t, OutgoingDgramState> outDgrams;
	std::unordered_map<std::uint32_t, ResolveStreamState> resolveStreams;
	std::unordered_map<std::uint32_t, FieldsState> fields;
	std::unordered_map<std::uint32_t, RequestState> requests;
	std::unordered_map<std::uint32_t, std::shared_ptr<std::vector<std::byte>>> outgoingBodies;
	std::unordered_map<std::uint32_t, RequestOptionsState> requestOptions;
	std::unordered_map<std::uint32_t, ResponseState> responses;
	std::unordered_map<std::uint32_t, std::vector<std::byte>> incomingBodies;
	std::unordered_map<std::uint32_t, FutureResponseState> futureResponses;
	std::unordered_map<std::uint32_t, FutureTrailersState> futureTrailers;
	std::unordered_map<std::uint32_t, std::uint8_t> terminals;

	std::uint32_t alloc() { return nextHandle++; }

	std::uint32_t makeError(std::string msg)
	{
		const std::uint32_t h = alloc();
		errors.emplace(h, std::move(msg));
		return h;
	}

	std::uint32_t makeReadyPollable()
	{
		const std::uint32_t h = alloc();
		pollables.emplace(h, PollableState { [] { return true; }, [] {} });
		return h;
	}

	std::uint32_t makeClockPollable(std::uint64_t deadlineNs)
	{
		const std::uint32_t h = alloc();
		pollables.emplace(h, PollableState {
			[this, deadlineNs] { return core.monotonicNowNs() >= deadlineNs; },
			[this, deadlineNs] {
				const std::uint64_t now = core.monotonicNowNs();
				if (deadlineNs > now) core.sleepNs(deadlineNs - now);
			}
		});
		return h;
	}

	std::uint32_t makeSocketPollable(const std::shared_ptr<WasiOpenSocket>& sock, bool wantWrite)
	{
		const std::uint32_t h = alloc();
		const auto check = [sock, wantWrite](int timeoutMs) -> bool {
			if (!sock || !sock->socket || !sock->socket->isValid()) return true;
			auto poller = Euph::Platform::createEventPoller();
			if (!poller) return true;
			const auto mask = wantWrite ? Elv::Io::EventMask::Write : Elv::Io::EventMask::Read;
			if (!poller->add(sock->socket->nativeHandle(), mask, 1u)) return true;
			std::array<Elv::Io::PollEvent, 1> ev {};
			const int n = poller->wait(ev, Elv::Io::EventDuration(std::chrono::milliseconds(timeoutMs)));
			return n > 0;
		};
		pollables.emplace(h, PollableState {
			[check] { return check(0); },
			[check] { (void)check(500); }
		});
		return h;
	}

	std::vector<std::byte> readStream(std::uint32_t h, std::size_t maxLen, WasiError& errOut)
	{
		errOut = WasiError::Success;
		auto it = inStreams.find(h);
		if (it == inStreams.end() || it->second.closed) {
			errOut = WasiError::Closed;
			return {};
		}
		InputStreamState& st = it->second;
		const std::size_t cap = std::min<std::size_t>(maxLen, 1024u * 1024u);
		std::vector<std::byte> buf(cap);
		if (st.kind == InputStreamState::Kind::Stdin) {
			const auto r = core.readStdin(buf);
			if (!r.ok()) { errOut = r.error; return {}; }
			if (r.value == 0) { st.closed = true; errOut = WasiError::Closed; return {}; }
			buf.resize(r.value);
			return buf;
		}
		if (st.kind == InputStreamState::Kind::File && st.file) {
			const auto r = core.preadFile(*st.file, buf, st.offset);
			if (!r.ok()) { errOut = r.error; return {}; }
			if (r.value == 0) { st.closed = true; errOut = WasiError::Closed; return {}; }
			st.offset += r.value;
			buf.resize(r.value);
			return buf;
		}
		if (st.kind == InputStreamState::Kind::Socket && st.socket) {
			const auto r = core.recvSocket(*st.socket, buf);
			if (!r.ok()) { errOut = r.error; return {}; }
			if (r.value == 0) { st.closed = true; errOut = WasiError::Closed; return {}; }
			buf.resize(r.value);
			return buf;
		}
		if (st.cursor >= st.memory.size()) {
			st.closed = true;
			errOut = WasiError::Closed;
			return {};
		}
		const std::size_t n = std::min(cap, st.memory.size() - st.cursor);
		buf.assign(st.memory.begin() + static_cast<std::ptrdiff_t>(st.cursor),
				   st.memory.begin() + static_cast<std::ptrdiff_t>(st.cursor + n));
		st.cursor += n;
		return buf;
	}

	WasiError writeStream(std::uint32_t h, std::span<const std::byte> data)
	{
		auto it = outStreams.find(h);
		if (it == outStreams.end() || it->second.closed) return WasiError::Closed;
		OutputStreamState& st = it->second;
		if (st.kind == OutputStreamState::Kind::Stdout) {
			return core.writeStdout(data).error;
		}
		if (st.kind == OutputStreamState::Kind::Stderr) {
			return core.writeStderr(data).error;
		}
		if (st.kind == OutputStreamState::Kind::File && st.file) {
			if (st.append) {
				st.file->append = true;
				return core.writeFile(*st.file, data).error;
			}
			const auto r = core.pwriteFile(*st.file, data, st.offset);
			if (r.ok()) st.offset += r.value;
			return r.error;
		}
		if (st.kind == OutputStreamState::Kind::Socket && st.socket) {
			return core.sendSocket(*st.socket, data).error;
		}
		if (st.memory) {
			st.memory->insert(st.memory->end(), data.begin(), data.end());
		}
		return WasiError::Success;
	}

	WasiError flushStream(std::uint32_t h)
	{
		auto it = outStreams.find(h);
		if (it == outStreams.end()) return WasiError::Closed;
		if (it->second.kind == OutputStreamState::Kind::Stdout) { core.flushStdout(); return WasiError::Success; }
		if (it->second.kind == OutputStreamState::Kind::Stderr) { core.flushStderr(); return WasiError::Success; }
		if (it->second.kind == OutputStreamState::Kind::File && it->second.file) {
			return core.flushFile(*it->second.file).error;
		}
		return WasiError::Success;
	}
};

WasiPreview2Host::WasiPreview2Host(WasiHostCore& core)
	: core_(core)
	, impl_(std::make_unique<Impl>(core))
{
}

WasiPreview2Host::~WasiPreview2Host() = default;

bool WasiPreview2Host::verifyBindings(const WASM::ComponentHostImports& imports,
									  std::string* missingOut)
{
	return WASM::Bindings::Generated::wasi_preview2::verifyInterfaceBindings(imports, missingOut);
}

void WasiPreview2Host::attach(WASM::Store& store, WASM::ComponentHostImports& imports)
{
	Impl& self = *impl_;

	const WASM::TypeId errorType = mintResource(store);
	const WASM::TypeId pollableType = mintResource(store);
	const WASM::TypeId inputStreamType = mintResource(store);
	const WASM::TypeId outputStreamType = mintResource(store);
	const WASM::TypeId termInType = mintResource(store);
	const WASM::TypeId termOutType = mintResource(store);
	const WASM::TypeId descriptorType = mintResource(store);
	const WASM::TypeId dirStreamType = mintResource(store);
	const WASM::TypeId networkType = mintResource(store);
	const WASM::TypeId tcpSocketType = mintResource(store);
	const WASM::TypeId udpSocketType = mintResource(store);
	const WASM::TypeId inDgramType = mintResource(store);
	const WASM::TypeId outDgramType = mintResource(store);
	const WASM::TypeId resolveStreamType = mintResource(store);
	const WASM::TypeId fieldsType = mintResource(store);
	const WASM::TypeId outBodyType = mintResource(store);
	const WASM::TypeId outReqType = mintResource(store);
	const WASM::TypeId reqOptsType = mintResource(store);
	const WASM::TypeId futTrailersType = mintResource(store);
	const WASM::TypeId inBodyType = mintResource(store);
	const WASM::TypeId inRespType = mintResource(store);
	const WASM::TypeId futRespType = mintResource(store);

	// 1. wasi:io/error
	auto ioError = std::make_shared<WASM::ComponentInstanceValue>();
	ioError->types["error"] = errorType;
	ioError->resourceDrops[errorType.value] = [&self](std::uint32_t h) { self.errors.erase(h); };
	ioError->functions["[method]error.to-debug-string"] = makeFn([&self](auto args, auto out) {
		const auto it = self.errors.find(handleOf(args[0]));
		out[0] = makeString(it != self.errors.end() ? it->second : "error");
	});
	registerWithAliases(imports, "wasi:io/error", "error", ioError);

	// 2. wasi:io/poll
	auto ioPoll = std::make_shared<WASM::ComponentInstanceValue>();
	ioPoll->types["pollable"] = pollableType;
	ioPoll->resourceDrops[pollableType.value] = [&self](std::uint32_t h) { self.pollables.erase(h); };
	ioPoll->functions["[method]pollable.ready"] = makeFn([&self](auto args, auto out) {
		const auto it = self.pollables.find(handleOf(args[0]));
		out[0] = makeBool(it == self.pollables.end() || it->second.isReady());
	});
	ioPoll->functions["[method]pollable.block"] = makeFn([&self](auto args, auto) {
		const auto it = self.pollables.find(handleOf(args[0]));
		if (it != self.pollables.end() && it->second.waitReady) it->second.waitReady();
	});
	ioPoll->functions["poll"] = makeFn([&self](auto args, auto out) {
		std::vector<CV> ready;
		const auto& list = args[0].elements;
		for (std::size_t i = 0; i < list.size(); ++i) {
			const auto it = self.pollables.find(handleOf(list[i]));
			if (it == self.pollables.end() || it->second.isReady()) {
				ready.push_back(makeU32(static_cast<std::uint32_t>(i)));
			}
		}
		if (ready.empty() && !list.empty()) {
			const auto it = self.pollables.find(handleOf(list[0]));
			if (it != self.pollables.end() && it->second.waitReady) it->second.waitReady();
			ready.push_back(makeU32(0));
		}
		out[0] = makeList(std::move(ready));
	});
	registerWithAliases(imports, "wasi:io/poll", "poll", ioPoll);

	// 3. wasi:io/streams
	auto ioStreams = std::make_shared<WASM::ComponentInstanceValue>();
	ioStreams->types["input-stream"] = inputStreamType;
	ioStreams->types["output-stream"] = outputStreamType;
	ioStreams->resourceDrops[inputStreamType.value] = [&self](std::uint32_t h) { self.inStreams.erase(h); };
	ioStreams->resourceDrops[outputStreamType.value] = [&self](std::uint32_t h) {
		(void)self.flushStream(h);
		self.outStreams.erase(h);
	};
	const auto doRead = [&self](std::span<const CV> args, std::span<CV> out) {
		WasiError err = WasiError::Success;
		auto bytes = self.readStream(handleOf(args[0]), static_cast<std::size_t>(args[1].u64), err);
		if (err == WasiError::Closed) out[0] = makeErr(makeStreamErrClosed());
		else if (err != WasiError::Success) out[0] = makeErr(makeStreamErrFailed(self.makeError(std::string(WasiHostCore::errorMessage(err)))));
		else out[0] = makeOk(makeByteList(bytes));
	};
	ioStreams->functions["[method]input-stream.read"] = makeFn(doRead);
	ioStreams->functions["[method]input-stream.blocking-read"] = makeFn(doRead);
	const auto doSkip = [&self](std::span<const CV> args, std::span<CV> out) {
		WasiError err = WasiError::Success;
		auto bytes = self.readStream(handleOf(args[0]), static_cast<std::size_t>(args[1].u64), err);
		if (err == WasiError::Closed) out[0] = makeErr(makeStreamErrClosed());
		else if (err != WasiError::Success) out[0] = makeErr(makeStreamErrFailed(self.makeError(std::string(WasiHostCore::errorMessage(err)))));
		else out[0] = makeOk(makeU64(bytes.size()));
	};
	ioStreams->functions["[method]input-stream.skip"] = makeFn(doSkip);
	ioStreams->functions["[method]input-stream.blocking-skip"] = makeFn(doSkip);
	ioStreams->functions["[method]input-stream.subscribe"] = makeFn([&self](auto args, auto out) {
		const auto it = self.inStreams.find(handleOf(args[0]));
		if (it != self.inStreams.end() && it->second.socket) {
			out[0] = makeOwn(self.makeSocketPollable(it->second.socket, false));
		} else {
			out[0] = makeOwn(self.makeReadyPollable());
		}
	});
	ioStreams->functions["[method]output-stream.check-write"] = makeFn([&self](auto args, auto out) {
		const auto it = self.outStreams.find(handleOf(args[0]));
		if (it == self.outStreams.end() || it->second.closed) out[0] = makeErr(makeStreamErrClosed());
		else out[0] = makeOk(makeU64(65536ull));
	});
	const auto doWrite = [&self](std::span<const CV> args, std::span<CV> out) {
		const auto bytes = extractByteList(args[1]);
		const WasiError err = self.writeStream(handleOf(args[0]), bytes);
		if (err != WasiError::Success) out[0] = makeErr(makeStreamErrFailed(self.makeError(std::string(WasiHostCore::errorMessage(err)))));
		else out[0] = makeOk();
	};
	ioStreams->functions["[method]output-stream.write"] = makeFn(doWrite);
	ioStreams->functions["[method]output-stream.blocking-write-and-flush"] = makeFn([&self](auto args, auto out) {
		const auto bytes = extractByteList(args[1]);
		WasiError err = self.writeStream(handleOf(args[0]), bytes);
		if (err == WasiError::Success) err = self.flushStream(handleOf(args[0]));
		if (err != WasiError::Success) out[0] = makeErr(makeStreamErrFailed(self.makeError(std::string(WasiHostCore::errorMessage(err)))));
		else out[0] = makeOk();
	});
	const auto doFlush = [&self](std::span<const CV> args, std::span<CV> out) {
		const WasiError err = self.flushStream(handleOf(args[0]));
		if (err != WasiError::Success) out[0] = makeErr(makeStreamErrFailed(self.makeError(std::string(WasiHostCore::errorMessage(err)))));
		else out[0] = makeOk();
	};
	ioStreams->functions["[method]output-stream.flush"] = makeFn(doFlush);
	ioStreams->functions["[method]output-stream.blocking-flush"] = makeFn(doFlush);
	ioStreams->functions["[method]output-stream.subscribe"] = makeFn([&self](auto args, auto out) {
		const auto it = self.outStreams.find(handleOf(args[0]));
		if (it != self.outStreams.end() && it->second.socket) {
			out[0] = makeOwn(self.makeSocketPollable(it->second.socket, true));
		} else {
			out[0] = makeOwn(self.makeReadyPollable());
		}
	});
	const auto doZeroes = [&self](std::span<const CV> args, std::span<CV> out) {
		const std::vector<std::byte> zeros(std::min<std::size_t>(static_cast<std::size_t>(args[1].u64), 1024u * 1024u), std::byte{ 0 });
		const WasiError err = self.writeStream(handleOf(args[0]), zeros);
		if (err != WasiError::Success) out[0] = makeErr(makeStreamErrFailed(self.makeError(std::string(WasiHostCore::errorMessage(err)))));
		else out[0] = makeOk();
	};
	ioStreams->functions["[method]output-stream.write-zeroes"] = makeFn(doZeroes);
	ioStreams->functions["[method]output-stream.blocking-write-zeroes-and-flush"] = makeFn(doZeroes);
	const auto doSplice = [&self](std::span<const CV> args, std::span<CV> out) {
		WasiError rerr = WasiError::Success;
		auto bytes = self.readStream(handleOf(args[1]), static_cast<std::size_t>(args[2].u64), rerr);
		if (rerr == WasiError::Closed) { out[0] = makeErr(makeStreamErrClosed()); return; }
		if (rerr != WasiError::Success) { out[0] = makeErr(makeStreamErrFailed(self.makeError(std::string(WasiHostCore::errorMessage(rerr))))); return; }
		const WasiError werr = self.writeStream(handleOf(args[0]), bytes);
		if (werr != WasiError::Success) { out[0] = makeErr(makeStreamErrFailed(self.makeError(std::string(WasiHostCore::errorMessage(werr))))); return; }
		out[0] = makeOk(makeU64(bytes.size()));
	};
	ioStreams->functions["[method]output-stream.splice"] = makeFn(doSplice);
	ioStreams->functions["[method]output-stream.blocking-splice"] = makeFn(doSplice);
	registerWithAliases(imports, "wasi:io/streams", "streams", ioStreams);

	// 4. wasi:clocks/{monotonic-clock, wall-clock}
	auto monoClock = std::make_shared<WASM::ComponentInstanceValue>();
	monoClock->functions["now"] = makeFn([&self](auto, auto out) { out[0] = makeU64(self.core.monotonicNowNs()); });
	monoClock->functions["resolution"] = makeFn([&self](auto, auto out) { out[0] = makeU64(self.core.monotonicResolutionNs()); });
	monoClock->functions["subscribe-instant"] = makeFn([&self](auto args, auto out) {
		out[0] = makeOwn(self.makeClockPollable(args[0].u64));
	});
	monoClock->functions["subscribe-duration"] = makeFn([&self](auto args, auto out) {
		out[0] = makeOwn(self.makeClockPollable(self.core.monotonicNowNs() + args[0].u64));
	});
	registerWithAliases(imports, "wasi:clocks/monotonic-clock", "monotonic-clock", monoClock);

	auto wallClock = std::make_shared<WASM::ComponentInstanceValue>();
	wallClock->functions["now"] = makeFn([&self](auto, auto out) {
		const auto [s, ns] = self.core.wallClockNow();
		out[0] = makeDatetime(s, ns);
	});
	wallClock->functions["resolution"] = makeFn([&self](auto, auto out) {
		const auto [s, ns] = self.core.wallClockResolution();
		out[0] = makeDatetime(s, ns);
	});
	registerWithAliases(imports, "wasi:clocks/wall-clock", "wall-clock", wallClock);

	// 5. wasi:random/{random, insecure, insecure-seed}
	auto randMod = std::make_shared<WASM::ComponentInstanceValue>();
	randMod->functions["get-random-bytes"] = makeFn([&self](auto args, auto out) {
		std::vector<std::byte> buf(std::min<std::size_t>(static_cast<std::size_t>(args[0].u64), 1024u * 1024u));
		self.core.fillRandomBytes(buf);
		out[0] = makeByteList(buf);
	});
	randMod->functions["get-random-u64"] = makeFn([&self](auto, auto out) { out[0] = makeU64(self.core.randomU64()); });
	registerWithAliases(imports, "wasi:random/random", "random", randMod);

	auto insecureMod = std::make_shared<WASM::ComponentInstanceValue>();
	insecureMod->functions["get-insecure-random-bytes"] = makeFn([&self](auto args, auto out) {
		std::vector<std::byte> buf(std::min<std::size_t>(static_cast<std::size_t>(args[0].u64), 1024u * 1024u));
		self.core.fillInsecureBytes(buf);
		out[0] = makeByteList(buf);
	});
	insecureMod->functions["get-insecure-random-u64"] = makeFn([&self](auto, auto out) { out[0] = makeU64(self.core.insecureU64()); });
	registerWithAliases(imports, "wasi:random/insecure", "insecure", insecureMod);

	auto seedMod = std::make_shared<WASM::ComponentInstanceValue>();
	seedMod->functions["insecure-seed"] = makeFn([&self](auto, auto out) {
		const auto [a, b] = self.core.insecureSeed();
		out[0] = makeTuple({ makeU64(a), makeU64(b) });
	});
	registerWithAliases(imports, "wasi:random/insecure-seed", "insecure-seed", seedMod);

	// 6. wasi:cli/*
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
	cliEnv->functions["initial-cwd"] = makeFn([&self](auto, auto out) {
		out[0] = self.core.initialCwd() ? makeSome(makeString(*self.core.initialCwd())) : makeNone();
	});
	registerWithAliases(imports, "wasi:cli/environment", "environment", cliEnv);

	auto cliExit = std::make_shared<WASM::ComponentInstanceValue>();
	cliExit->functions["exit"] = makeFn([&self](auto args, auto) {
		self.core.recordExit(args[0].discriminant == 0 ? 0 : 1, false);
	});
	registerWithAliases(imports, "wasi:cli/exit", "exit", cliExit);

	auto cliIn = std::make_shared<WASM::ComponentInstanceValue>();
	cliIn->functions["get-stdin"] = makeFn([&self](auto, auto out) {
		const std::uint32_t h = self.alloc();
		Impl::InputStreamState st;
		st.kind = Impl::InputStreamState::Kind::Stdin;
		st.closed = !self.core.hasTerminalSink();
		self.inStreams.emplace(h, std::move(st));
		out[0] = makeOwn(h);
	});
	registerWithAliases(imports, "wasi:cli/stdin", "stdin", cliIn);

	auto cliOut = std::make_shared<WASM::ComponentInstanceValue>();
	cliOut->functions["get-stdout"] = makeFn([&self](auto, auto out) {
		const std::uint32_t h = self.alloc();
		Impl::OutputStreamState st;
		st.kind = Impl::OutputStreamState::Kind::Stdout;
		st.closed = !self.core.hasTerminalSink();
		self.outStreams.emplace(h, std::move(st));
		out[0] = makeOwn(h);
	});
	registerWithAliases(imports, "wasi:cli/stdout", "stdout", cliOut);

	auto cliErr = std::make_shared<WASM::ComponentInstanceValue>();
	cliErr->functions["get-stderr"] = makeFn([&self](auto, auto out) {
		const std::uint32_t h = self.alloc();
		Impl::OutputStreamState st;
		st.kind = Impl::OutputStreamState::Kind::Stderr;
		st.closed = !self.core.hasTerminalSink();
		self.outStreams.emplace(h, std::move(st));
		out[0] = makeOwn(h);
	});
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
		const std::uint32_t h = self.alloc();
		self.terminals[h] = 0;
		out[0] = makeSome(makeOwn(h));
	});
	registerWithAliases(imports, "wasi:cli/terminal-stdin", "terminal-stdin", termStdin);

	auto termStdout = std::make_shared<WASM::ComponentInstanceValue>();
	termStdout->functions["get-terminal-stdout"] = makeFn([&self](auto, auto out) {
		if (!self.core.isStdoutTty()) { out[0] = makeNone(); return; }
		const std::uint32_t h = self.alloc();
		self.terminals[h] = 1;
		out[0] = makeSome(makeOwn(h));
	});
	registerWithAliases(imports, "wasi:cli/terminal-stdout", "terminal-stdout", termStdout);

	auto termStderr = std::make_shared<WASM::ComponentInstanceValue>();
	termStderr->functions["get-terminal-stderr"] = makeFn([&self](auto, auto out) {
		if (!self.core.isStderrTty()) { out[0] = makeNone(); return; }
		const std::uint32_t h = self.alloc();
		self.terminals[h] = 2;
		out[0] = makeSome(makeOwn(h));
	});
	registerWithAliases(imports, "wasi:cli/terminal-stderr", "terminal-stderr", termStderr);

	// 7. wasi:filesystem/{types, preopens}
	auto fsTypes = std::make_shared<WASM::ComponentInstanceValue>();
	fsTypes->types["descriptor"] = descriptorType;
	fsTypes->types["directory-entry-stream"] = dirStreamType;
	fsTypes->resourceDrops[descriptorType.value] = [&self](std::uint32_t h) {
		auto it = self.descriptors.find(h);
		if (it != self.descriptors.end()) {
			if (it->second) (void)self.core.closeFile(*it->second);
			self.descriptors.erase(it);
		}
	};
	fsTypes->resourceDrops[dirStreamType.value] = [&self](std::uint32_t h) { self.dirStreams.erase(h); };

	const auto getDesc = [&self](const CV& v) -> std::shared_ptr<WasiOpenFile> {
		const auto it = self.descriptors.find(handleOf(v));
		return it != self.descriptors.end() ? it->second : nullptr;
	};
	fsTypes->functions["[method]descriptor.read-via-stream"] = makeFn([&self, getDesc](auto args, auto out) {
		auto f = getDesc(args[0]);
		if (!f) { out[0] = makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(WasiError::BadDescriptor))); return; }
		const std::uint32_t h = self.alloc();
		Impl::InputStreamState st; st.kind = Impl::InputStreamState::Kind::File; st.file = f; st.offset = args[1].u64;
		self.inStreams.emplace(h, std::move(st));
		out[0] = makeOk(makeOwn(h));
	});
	fsTypes->functions["[method]descriptor.write-via-stream"] = makeFn([&self, getDesc](auto args, auto out) {
		auto f = getDesc(args[0]);
		if (!f) { out[0] = makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(WasiError::BadDescriptor))); return; }
		const std::uint32_t h = self.alloc();
		Impl::OutputStreamState st; st.kind = Impl::OutputStreamState::Kind::File; st.file = f; st.offset = args[1].u64;
		self.outStreams.emplace(h, std::move(st));
		out[0] = makeOk(makeOwn(h));
	});
	fsTypes->functions["[method]descriptor.append-via-stream"] = makeFn([&self, getDesc](auto args, auto out) {
		auto f = getDesc(args[0]);
		if (!f) { out[0] = makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(WasiError::BadDescriptor))); return; }
		const std::uint32_t h = self.alloc();
		Impl::OutputStreamState st; st.kind = Impl::OutputStreamState::Kind::File; st.file = f; st.append = true;
		self.outStreams.emplace(h, std::move(st));
		out[0] = makeOk(makeOwn(h));
	});
	fsTypes->functions["[method]descriptor.advise"] = makeFn([](auto, auto out) { out[0] = makeOk(); });
	const auto doSync = [&self, getDesc](std::span<const CV> args, std::span<CV> out) {
		auto f = getDesc(args[0]);
		if (!f) { out[0] = makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(WasiError::BadDescriptor))); return; }
		const auto st = self.core.flushFile(*f);
		out[0] = st.ok() ? makeOk() : makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(st.error)));
	};
	fsTypes->functions["[method]descriptor.sync-data"] = makeFn(doSync);
	fsTypes->functions["[method]descriptor.sync"] = makeFn(doSync);
	fsTypes->functions["[method]descriptor.get-flags"] = makeFn([getDesc](auto args, auto out) {
		auto f = getDesc(args[0]);
		if (!f) { out[0] = makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(WasiError::BadDescriptor))); return; }
		out[0] = makeOk(makeFlags({ f->readable, f->writable, false, false, false, f->isDirectory && f->writable }));
	});
	fsTypes->functions["[method]descriptor.get-type"] = makeFn([&self, getDesc](auto args, auto out) {
		auto f = getDesc(args[0]);
		if (!f) { out[0] = makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(WasiError::BadDescriptor))); return; }
		const auto st = self.core.statFile(*f);
		out[0] = st.ok() ? makeOk(makeEnum(descriptorTypeOf(st.value.type)))
						 : makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(st.error)));
	});
	fsTypes->functions["[method]descriptor.set-size"] = makeFn([&self, getDesc](auto args, auto out) {
		auto f = getDesc(args[0]);
		if (!f) { out[0] = makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(WasiError::BadDescriptor))); return; }
		const auto st = self.core.setFileSize(*f, args[1].u64);
		out[0] = st.ok() ? makeOk() : makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(st.error)));
	});
	fsTypes->functions["[method]descriptor.read"] = makeFn([&self, getDesc](auto args, auto out) {
		auto f = getDesc(args[0]);
		if (!f) { out[0] = makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(WasiError::BadDescriptor))); return; }
		const std::size_t len = std::min<std::size_t>(static_cast<std::size_t>(args[1].u64), 1024u * 1024u);
		std::vector<std::byte> buf(len);
		const auto r = self.core.preadFile(*f, buf, args[2].u64);
		if (!r.ok()) { out[0] = makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(r.error))); return; }
		buf.resize(r.value);
		out[0] = makeOk(makeTuple({ makeByteList(buf), makeBool(r.value < len) }));
	});
	fsTypes->functions["[method]descriptor.write"] = makeFn([&self, getDesc](auto args, auto out) {
		auto f = getDesc(args[0]);
		if (!f) { out[0] = makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(WasiError::BadDescriptor))); return; }
		const auto data = extractByteList(args[1]);
		const auto r = self.core.pwriteFile(*f, data, args[2].u64);
		out[0] = r.ok() ? makeOk(makeU64(r.value)) : makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(r.error)));
	});
	fsTypes->functions["[method]descriptor.read-directory"] = makeFn([&self, getDesc](auto args, auto out) {
		auto f = getDesc(args[0]);
		if (!f) { out[0] = makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(WasiError::BadDescriptor))); return; }
		const auto r = self.core.readDirectory(*f);
		if (!r.ok()) { out[0] = makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(r.error))); return; }
		const std::uint32_t h = self.alloc();
		self.dirStreams.emplace(h, Impl::DirStreamState { r.value, 0 });
		out[0] = makeOk(makeOwn(h));
	});
	fsTypes->functions["[method]directory-entry-stream.read-directory-entry"] = makeFn([&self](auto args, auto out) {
		auto it = self.dirStreams.find(handleOf(args[0]));
		if (it == self.dirStreams.end()) { out[0] = makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(WasiError::BadDescriptor))); return; }
		if (it->second.cursor >= it->second.entries.size()) { out[0] = makeOk(makeNone()); return; }
		const WasiDirEntry& e = it->second.entries[it->second.cursor++];
		out[0] = makeOk(makeSome(makeRecord({ makeEnum(descriptorTypeOf(e.type)), makeString(e.name) })));
	});
	fsTypes->functions["[method]descriptor.create-directory-at"] = makeFn([&self, getDesc](auto args, auto out) {
		auto f = getDesc(args[0]);
		if (!f) { out[0] = makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(WasiError::BadDescriptor))); return; }
		const auto st = self.core.createDirectoryAt(*f, args[1].string);
		out[0] = st.ok() ? makeOk() : makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(st.error)));
	});
	fsTypes->functions["[method]descriptor.stat"] = makeFn([&self, getDesc](auto args, auto out) {
		auto f = getDesc(args[0]);
		if (!f) { out[0] = makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(WasiError::BadDescriptor))); return; }
		const auto st = self.core.statFile(*f);
		out[0] = st.ok() ? makeOk(makeDescriptorStat(st.value))
						 : makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(st.error)));
	});
	fsTypes->functions["[method]descriptor.stat-at"] = makeFn([&self, getDesc](auto args, auto out) {
		auto f = getDesc(args[0]);
		if (!f) { out[0] = makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(WasiError::BadDescriptor))); return; }
		const auto st = self.core.statAt(*f, args[2].string);
		out[0] = st.ok() ? makeOk(makeDescriptorStat(st.value))
						 : makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(st.error)));
	});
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
	});
	fsTypes->functions["[method]descriptor.remove-directory-at"] = makeFn([&self, getDesc](auto args, auto out) {
		auto f = getDesc(args[0]);
		if (!f) { out[0] = makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(WasiError::BadDescriptor))); return; }
		const auto st = self.core.removeDirectoryAt(*f, args[1].string);
		out[0] = st.ok() ? makeOk() : makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(st.error)));
	});
	fsTypes->functions["[method]descriptor.rename-at"] = makeFn([&self, getDesc](auto args, auto out) {
		auto oldD = getDesc(args[0]);
		auto newD = getDesc(args[2]);
		if (!oldD || !newD) { out[0] = makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(WasiError::BadDescriptor))); return; }
		const auto st = self.core.renameAt(*oldD, args[1].string, *newD, args[3].string);
		out[0] = st.ok() ? makeOk() : makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(st.error)));
	});
	fsTypes->functions["[method]descriptor.unlink-file-at"] = makeFn([&self, getDesc](auto args, auto out) {
		auto f = getDesc(args[0]);
		if (!f) { out[0] = makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(WasiError::BadDescriptor))); return; }
		const auto st = self.core.unlinkFileAt(*f, args[1].string);
		out[0] = st.ok() ? makeOk() : makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(st.error)));
	});
	fsTypes->functions["[method]descriptor.is-same-object"] = makeFn([getDesc](auto args, auto out) {
		auto a = getDesc(args[0]);
		auto b = getDesc(args[1]);
		out[0] = makeBool(a && b && a->physFsPath == b->physFsPath);
	});
	fsTypes->functions["[method]descriptor.metadata-hash"] = makeFn([getDesc](auto args, auto out) {
		auto f = getDesc(args[0]);
		if (!f) { out[0] = makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(WasiError::BadDescriptor))); return; }
		out[0] = makeOk(makeRecord({ makeU64(WasiHostCore::pathInode(f->physFsPath)), makeU64(0) }));
	});
	fsTypes->functions["[method]descriptor.metadata-hash-at"] = makeFn([&self, getDesc](auto args, auto out) {
		auto f = getDesc(args[0]);
		if (!f) { out[0] = makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(WasiError::BadDescriptor))); return; }
		const auto resolved = self.core.resolvePathFrom(*f, args[2].string);
		if (!resolved.ok()) { out[0] = makeErr(makeEnum(WasiHostCore::toFilesystemErrorCode(resolved.error))); return; }
		out[0] = makeOk(makeRecord({ makeU64(WasiHostCore::pathInode(resolved.value)), makeU64(0) }));
	});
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

	// 8. wasi:sockets/*
	auto netMod = std::make_shared<WASM::ComponentInstanceValue>();
	netMod->types["network"] = networkType;
	netMod->resourceDrops[networkType.value] = [&self](std::uint32_t h) { self.networks.erase(h); };
	registerWithAliases(imports, "wasi:sockets/network", "network", netMod);

	auto instNet = std::make_shared<WASM::ComponentInstanceValue>();
	instNet->functions["instance-network"] = makeFn([&self](auto, auto out) {
		const std::uint32_t h = self.alloc();
		self.networks[h] = true;
		out[0] = makeOwn(h);
	});
	registerWithAliases(imports, "wasi:sockets/instance-network", "instance-network", instNet);

	auto dnsMod = std::make_shared<WASM::ComponentInstanceValue>();
	dnsMod->types["resolve-address-stream"] = resolveStreamType;
	dnsMod->resourceDrops[resolveStreamType.value] = [&self](std::uint32_t h) { self.resolveStreams.erase(h); };
	dnsMod->functions["resolve-addresses"] = makeFn([&self](auto args, auto out) {
		const auto res = self.core.resolveAddresses(args[1].string);
		if (!res.ok()) { out[0] = makeErr(makeEnum(WasiHostCore::toSocketErrorCode(res.error))); return; }
		const std::uint32_t h = self.alloc();
		self.resolveStreams.emplace(h, Impl::ResolveStreamState { res.value, 0 });
		out[0] = makeOk(makeOwn(h));
	});
	dnsMod->functions["[method]resolve-address-stream.resolve-next-address"] = makeFn([&self](auto args, auto out) {
		auto it = self.resolveStreams.find(handleOf(args[0]));
		if (it == self.resolveStreams.end()) { out[0] = makeErr(makeEnum(WasiHostCore::toSocketErrorCode(WasiError::Invalid))); return; }
		if (it->second.cursor >= it->second.endpoints.size()) { out[0] = makeOk(makeNone()); return; }
		out[0] = makeOk(makeSome(endpointToIpAddress(it->second.endpoints[it->second.cursor++])));
	});
	dnsMod->functions["[method]resolve-address-stream.subscribe"] = makeFn([&self](auto, auto out) {
		out[0] = makeOwn(self.makeReadyPollable());
	});
	registerWithAliases(imports, "wasi:sockets/ip-name-lookup", "ip-name-lookup", dnsMod);

	auto tcpMod = std::make_shared<WASM::ComponentInstanceValue>();
	tcpMod->types["tcp-socket"] = tcpSocketType;
	tcpMod->resourceDrops[tcpSocketType.value] = [&self](std::uint32_t h) {
		auto it = self.tcpSockets.find(h);
		if (it != self.tcpSockets.end()) {
			if (it->second) self.core.closeSocket(*it->second);
			self.tcpSockets.erase(it);
		}
	};
	const auto getTcp = [&self](const CV& v) -> std::shared_ptr<WasiOpenSocket> {
		auto it = self.tcpSockets.find(handleOf(v));
		return it != self.tcpSockets.end() ? it->second : nullptr;
	};
	tcpMod->functions["[method]tcp-socket.start-bind"] = makeFn([&self, getTcp](auto args, auto out) {
		auto s = getTcp(args[0]);
		auto ep = ipSocketAddressToEndpoint(args[2]);
		if (!s || !ep) { out[0] = makeErr(makeEnum(WasiHostCore::toSocketErrorCode(WasiError::Invalid))); return; }
		const auto st = self.core.bindSocket(*s, *ep);
		out[0] = st.ok() ? makeOk() : makeErr(makeEnum(WasiHostCore::toSocketErrorCode(st.error)));
	});
	tcpMod->functions["[method]tcp-socket.finish-bind"] = makeFn([](auto, auto out) { out[0] = makeOk(); });
	tcpMod->functions["[method]tcp-socket.start-connect"] = makeFn([&self, getTcp](auto args, auto out) {
		auto s = getTcp(args[0]);
		auto ep = ipSocketAddressToEndpoint(args[2]);
		if (!s || !ep) { out[0] = makeErr(makeEnum(WasiHostCore::toSocketErrorCode(WasiError::Invalid))); return; }
		const auto st = self.core.connectSocket(*s, *ep);
		out[0] = st.ok() ? makeOk() : makeErr(makeEnum(WasiHostCore::toSocketErrorCode(st.error)));
	});
	tcpMod->functions["[method]tcp-socket.finish-connect"] = makeFn([&self, getTcp](auto args, auto out) {
		auto s = getTcp(args[0]);
		if (!s || !s->connected) { out[0] = makeErr(makeEnum(WasiHostCore::toSocketErrorCode(WasiError::Invalid))); return; }
		const std::uint32_t inH = self.alloc();
		Impl::InputStreamState is; is.kind = Impl::InputStreamState::Kind::Socket; is.socket = s;
		self.inStreams.emplace(inH, std::move(is));
		const std::uint32_t outH = self.alloc();
		Impl::OutputStreamState os; os.kind = Impl::OutputStreamState::Kind::Socket; os.socket = s;
		self.outStreams.emplace(outH, std::move(os));
		out[0] = makeOk(makeTuple({ makeOwn(inH), makeOwn(outH) }));
	});
	tcpMod->functions["[method]tcp-socket.start-listen"] = makeFn([&self, getTcp](auto args, auto out) {
		auto s = getTcp(args[0]);
		if (!s) { out[0] = makeErr(makeEnum(WasiHostCore::toSocketErrorCode(WasiError::Invalid))); return; }
		const auto st = self.core.listenSocket(*s);
		out[0] = st.ok() ? makeOk() : makeErr(makeEnum(WasiHostCore::toSocketErrorCode(st.error)));
	});
	tcpMod->functions["[method]tcp-socket.finish-listen"] = makeFn([](auto, auto out) { out[0] = makeOk(); });
	tcpMod->functions["[method]tcp-socket.accept"] = makeFn([&self, getTcp](auto args, auto out) {
		auto s = getTcp(args[0]);
		if (!s) { out[0] = makeErr(makeEnum(WasiHostCore::toSocketErrorCode(WasiError::Invalid))); return; }
		const auto acc = self.core.acceptSocket(*s);
		if (!acc.ok()) { out[0] = makeErr(makeEnum(WasiHostCore::toSocketErrorCode(acc.error))); return; }
		const std::uint32_t sh = self.alloc();
		self.tcpSockets.emplace(sh, acc.value);
		const std::uint32_t inH = self.alloc();
		Impl::InputStreamState is; is.kind = Impl::InputStreamState::Kind::Socket; is.socket = acc.value;
		self.inStreams.emplace(inH, std::move(is));
		const std::uint32_t outH = self.alloc();
		Impl::OutputStreamState os; os.kind = Impl::OutputStreamState::Kind::Socket; os.socket = acc.value;
		self.outStreams.emplace(outH, std::move(os));
		out[0] = makeOk(makeTuple({ makeOwn(sh), makeOwn(inH), makeOwn(outH) }));
	});
	tcpMod->functions["[method]tcp-socket.local-address"] = makeFn([getTcp](auto args, auto out) {
		auto s = getTcp(args[0]);
		if (!s || !s->boundEndpoint) { out[0] = makeErr(makeEnum(WasiHostCore::toSocketErrorCode(WasiError::Invalid))); return; }
		out[0] = makeOk(endpointToIpSocketAddress(*s->boundEndpoint));
	});
	tcpMod->functions["[method]tcp-socket.remote-address"] = makeFn([getTcp](auto args, auto out) {
		auto s = getTcp(args[0]);
		if (!s || !s->remoteEndpoint) { out[0] = makeErr(makeEnum(WasiHostCore::toSocketErrorCode(WasiError::Invalid))); return; }
		out[0] = makeOk(endpointToIpSocketAddress(*s->remoteEndpoint));
	});
	tcpMod->functions["[method]tcp-socket.is-listening"] = makeFn([getTcp](auto args, auto out) {
		auto s = getTcp(args[0]); out[0] = makeBool(s && s->listening);
	});
	tcpMod->functions["[method]tcp-socket.address-family"] = makeFn([getTcp](auto args, auto out) {
		auto s = getTcp(args[0]);
		out[0] = makeEnum((s && s->family == Euph::Io::AddressFamily::IPV6) ? 1u : 0u);
	});
	tcpMod->functions["[method]tcp-socket.set-listen-backlog-size"] = makeFn([](auto, auto out) { out[0] = makeOk(); });
	tcpMod->functions["[method]tcp-socket.subscribe"] = makeFn([&self, getTcp](auto args, auto out) {
		out[0] = makeOwn(self.makeSocketPollable(getTcp(args[0]), false));
	});
	tcpMod->functions["[method]tcp-socket.shutdown"] = makeFn([&self, getTcp](auto args, auto out) {
		auto s = getTcp(args[0]);
		if (!s) { out[0] = makeErr(makeEnum(WasiHostCore::toSocketErrorCode(WasiError::Invalid))); return; }
		const bool rd = args[1].discriminant == 0 || args[1].discriminant == 2;
		const bool wr = args[1].discriminant == 1 || args[1].discriminant == 2;
		const auto st = self.core.shutdownSocket(*s, rd, wr);
		out[0] = st.ok() ? makeOk() : makeErr(makeEnum(WasiHostCore::toSocketErrorCode(st.error)));
	});
	registerWithAliases(imports, "wasi:sockets/tcp", "tcp", tcpMod);

	auto tcpCreate = std::make_shared<WASM::ComponentInstanceValue>();
	tcpCreate->functions["create-tcp-socket"] = makeFn([&self](auto args, auto out) {
		const auto fam = args[0].discriminant == 1 ? Euph::Io::AddressFamily::IPV6 : Euph::Io::AddressFamily::IPV4;
		const auto res = self.core.createSocket(fam, Euph::Io::SocketType::TCP);
		if (!res.ok()) { out[0] = makeErr(makeEnum(WasiHostCore::toSocketErrorCode(res.error))); return; }
		const std::uint32_t h = self.alloc();
		self.tcpSockets.emplace(h, res.value);
		out[0] = makeOk(makeOwn(h));
	});
	registerWithAliases(imports, "wasi:sockets/tcp-create-socket", "tcp-create-socket", tcpCreate);

	auto udpMod = std::make_shared<WASM::ComponentInstanceValue>();
	udpMod->types["udp-socket"] = udpSocketType;
	udpMod->types["incoming-datagram-stream"] = inDgramType;
	udpMod->types["outgoing-datagram-stream"] = outDgramType;
	udpMod->resourceDrops[udpSocketType.value] = [&self](std::uint32_t h) {
		auto it = self.udpSockets.find(h);
		if (it != self.udpSockets.end()) {
			if (it->second) self.core.closeSocket(*it->second);
			self.udpSockets.erase(it);
		}
	};
	udpMod->resourceDrops[inDgramType.value] = [&self](std::uint32_t h) { self.inDgrams.erase(h); };
	udpMod->resourceDrops[outDgramType.value] = [&self](std::uint32_t h) { self.outDgrams.erase(h); };
	const auto getUdp = [&self](const CV& v) -> std::shared_ptr<WasiOpenSocket> {
		auto it = self.udpSockets.find(handleOf(v));
		return it != self.udpSockets.end() ? it->second : nullptr;
	};
	udpMod->functions["[method]udp-socket.start-bind"] = makeFn([&self, getUdp](auto args, auto out) {
		auto s = getUdp(args[0]);
		auto ep = ipSocketAddressToEndpoint(args[2]);
		if (!s || !ep) { out[0] = makeErr(makeEnum(WasiHostCore::toSocketErrorCode(WasiError::Invalid))); return; }
		const auto st = self.core.bindSocket(*s, *ep);
		out[0] = st.ok() ? makeOk() : makeErr(makeEnum(WasiHostCore::toSocketErrorCode(st.error)));
	});
	udpMod->functions["[method]udp-socket.finish-bind"] = makeFn([](auto, auto out) { out[0] = makeOk(); });
	udpMod->functions["[method]udp-socket.stream"] = makeFn([&self, getUdp](auto args, auto out) {
		auto s = getUdp(args[0]);
		if (!s) { out[0] = makeErr(makeEnum(WasiHostCore::toSocketErrorCode(WasiError::Invalid))); return; }
		std::optional<Elv::Net::Endpoint> remote;
		if (args[1].hasValue && !args[1].elements.empty()) {
			remote = ipSocketAddressToEndpoint(args[1].elements[0]);
		}
		const std::uint32_t inH = self.alloc();
		self.inDgrams.emplace(inH, Impl::IncomingDgramState { s });
		const std::uint32_t outH = self.alloc();
		self.outDgrams.emplace(outH, Impl::OutgoingDgramState { s, remote });
		out[0] = makeOk(makeTuple({ makeOwn(inH), makeOwn(outH) }));
	});
	udpMod->functions["[method]incoming-datagram-stream.receive"] = makeFn([&self](auto args, auto out) {
		auto it = self.inDgrams.find(handleOf(args[0]));
		if (it == self.inDgrams.end() || !it->second.socket) { out[0] = makeErr(makeEnum(WasiHostCore::toSocketErrorCode(WasiError::Invalid))); return; }
		const auto res = self.core.recvDatagram(*it->second.socket, 65536);
		if (!res.ok()) {
			if (res.error == WasiError::WouldBlock) { out[0] = makeOk(makeList({})); return; }
			out[0] = makeErr(makeEnum(WasiHostCore::toSocketErrorCode(res.error)));
			return;
		}
		out[0] = makeOk(makeList({ makeRecord({ makeByteList(res.value.first), endpointToIpSocketAddress(res.value.second) }) }));
	});
	udpMod->functions["[method]incoming-datagram-stream.subscribe"] = makeFn([&self](auto args, auto out) {
		auto it = self.inDgrams.find(handleOf(args[0]));
		out[0] = makeOwn(self.makeSocketPollable(it != self.inDgrams.end() ? it->second.socket : nullptr, false));
	});
	udpMod->functions["[method]outgoing-datagram-stream.check-send"] = makeFn([](auto, auto out) { out[0] = makeOk(makeU64(16)); });
	udpMod->functions["[method]outgoing-datagram-stream.send"] = makeFn([&self](auto args, auto out) {
		auto it = self.outDgrams.find(handleOf(args[0]));
		if (it == self.outDgrams.end() || !it->second.socket) { out[0] = makeErr(makeEnum(WasiHostCore::toSocketErrorCode(WasiError::Invalid))); return; }
		std::uint64_t sent = 0;
		for (const CV& dgram : args[1].elements) {
			if (dgram.elements.size() < 2) continue;
			const auto payload = extractByteList(dgram.elements[0]);
			std::optional<Elv::Net::Endpoint> to = it->second.remote;
			if (dgram.elements[1].hasValue && !dgram.elements[1].elements.empty()) {
				to = ipSocketAddressToEndpoint(dgram.elements[1].elements[0]);
			}
			if (!to) { out[0] = makeErr(makeEnum(WasiHostCore::toSocketErrorCode(WasiError::Invalid))); return; }
			const auto st = self.core.sendDatagram(*it->second.socket, *to, payload);
			if (!st.ok()) { out[0] = makeErr(makeEnum(WasiHostCore::toSocketErrorCode(st.error))); return; }
			++sent;
		}
		out[0] = makeOk(makeU64(sent));
	});
	udpMod->functions["[method]outgoing-datagram-stream.subscribe"] = makeFn([&self](auto args, auto out) {
		auto it = self.outDgrams.find(handleOf(args[0]));
		out[0] = makeOwn(self.makeSocketPollable(it != self.outDgrams.end() ? it->second.socket : nullptr, true));
	});
	udpMod->functions["[method]udp-socket.local-address"] = makeFn([getUdp](auto args, auto out) {
		auto s = getUdp(args[0]);
		if (!s || !s->boundEndpoint) { out[0] = makeErr(makeEnum(WasiHostCore::toSocketErrorCode(WasiError::Invalid))); return; }
		out[0] = makeOk(endpointToIpSocketAddress(*s->boundEndpoint));
	});
	udpMod->functions["[method]udp-socket.remote-address"] = makeFn([getUdp](auto args, auto out) {
		auto s = getUdp(args[0]);
		if (!s || !s->remoteEndpoint) { out[0] = makeErr(makeEnum(WasiHostCore::toSocketErrorCode(WasiError::Invalid))); return; }
		out[0] = makeOk(endpointToIpSocketAddress(*s->remoteEndpoint));
	});
	udpMod->functions["[method]udp-socket.address-family"] = makeFn([getUdp](auto args, auto out) {
		auto s = getUdp(args[0]);
		out[0] = makeEnum((s && s->family == Euph::Io::AddressFamily::IPV6) ? 1u : 0u);
	});
	udpMod->functions["[method]udp-socket.subscribe"] = makeFn([&self, getUdp](auto args, auto out) {
		out[0] = makeOwn(self.makeSocketPollable(getUdp(args[0]), false));
	});
	registerWithAliases(imports, "wasi:sockets/udp", "udp", udpMod);

	auto udpCreate = std::make_shared<WASM::ComponentInstanceValue>();
	udpCreate->functions["create-udp-socket"] = makeFn([&self](auto args, auto out) {
		const auto fam = args[0].discriminant == 1 ? Euph::Io::AddressFamily::IPV6 : Euph::Io::AddressFamily::IPV4;
		const auto res = self.core.createSocket(fam, Euph::Io::SocketType::UDP);
		if (!res.ok()) { out[0] = makeErr(makeEnum(WasiHostCore::toSocketErrorCode(res.error))); return; }
		const std::uint32_t h = self.alloc();
		self.udpSockets.emplace(h, res.value);
		out[0] = makeOk(makeOwn(h));
	});
	registerWithAliases(imports, "wasi:sockets/udp-create-socket", "udp-create-socket", udpCreate);

	// 9. wasi:http/{types, outgoing-handler}
	auto httpTypes = std::make_shared<WASM::ComponentInstanceValue>();
	httpTypes->types["fields"] = fieldsType;
	httpTypes->types["outgoing-body"] = outBodyType;
	httpTypes->types["outgoing-request"] = outReqType;
	httpTypes->types["request-options"] = reqOptsType;
	httpTypes->types["future-trailers"] = futTrailersType;
	httpTypes->types["incoming-body"] = inBodyType;
	httpTypes->types["incoming-response"] = inRespType;
	httpTypes->types["future-incoming-response"] = futRespType;
	httpTypes->resourceDrops[fieldsType.value] = [&self](std::uint32_t h) { self.fields.erase(h); };
	httpTypes->resourceDrops[outBodyType.value] = [&self](std::uint32_t h) { self.outgoingBodies.erase(h); };
	httpTypes->resourceDrops[outReqType.value] = [&self](std::uint32_t h) { self.requests.erase(h); };
	httpTypes->resourceDrops[reqOptsType.value] = [&self](std::uint32_t h) { self.requestOptions.erase(h); };
	httpTypes->resourceDrops[futTrailersType.value] = [&self](std::uint32_t h) { self.futureTrailers.erase(h); };
	httpTypes->resourceDrops[inBodyType.value] = [&self](std::uint32_t h) { self.incomingBodies.erase(h); };
	httpTypes->resourceDrops[inRespType.value] = [&self](std::uint32_t h) { self.responses.erase(h); };
	httpTypes->resourceDrops[futRespType.value] = [&self](std::uint32_t h) { self.futureResponses.erase(h); };

	httpTypes->functions["[constructor]fields"] = makeFn([&self](auto, auto out) {
		const std::uint32_t h = self.alloc(); self.fields[h] = {}; out[0] = makeOwn(h);
	});
	httpTypes->functions["[method]fields.get"] = makeFn([&self](auto args, auto out) {
		std::vector<CV> vals;
		auto it = self.fields.find(handleOf(args[0]));
		if (it != self.fields.end()) {
			for (const auto& [k, v] : it->second.entries) {
				if (k == args[1].string) vals.push_back(makeByteList(v));
			}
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
		if (it == self.fields.end()) { out[0] = makeErr(makeVariant(7, makeSome(makeString("bad fields")))); return; }
		auto& e = it->second.entries;
		e.erase(std::remove_if(e.begin(), e.end(), [&](const auto& p) { return p.first == args[1].string; }), e.end());
		for (const CV& v : args[2].elements) e.emplace_back(args[1].string, extractByteList(v));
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
	httpTypes->functions["[method]outgoing-body.write"] = makeFn([&self](auto args, auto out) {
		auto it = self.outgoingBodies.find(handleOf(args[0]));
		if (it == self.outgoingBodies.end()) { out[0] = makeErr(makeU8(0)); return; }
		const std::uint32_t h = self.alloc();
		Impl::OutputStreamState st; st.kind = Impl::OutputStreamState::Kind::Memory; st.memory = it->second;
		self.outStreams.emplace(h, std::move(st));
		out[0] = makeOk(makeOwn(h));
	});
	httpTypes->functions["[static]outgoing-body.finish"] = makeFn([&self](auto args, auto out) {
		self.outgoingBodies.erase(handleOf(args[0]));
		out[0] = makeOk();
	});
	httpTypes->functions["[constructor]outgoing-request"] = makeFn([&self](auto args, auto out) {
		const std::uint32_t h = self.alloc();
		Impl::RequestState req; req.headersHandle = handleOf(args[0]);
		self.requests.emplace(h, std::move(req));
		out[0] = makeOwn(h);
	});
	httpTypes->functions["[method]outgoing-request.body"] = makeFn([&self](auto args, auto out) {
		auto it = self.requests.find(handleOf(args[0]));
		if (it == self.requests.end() || it->second.bodyTaken) { out[0] = makeErr(makeU8(0)); return; }
		it->second.bodyTaken = true;
		const std::uint32_t h = self.alloc();
		self.outgoingBodies.emplace(h, it->second.body);
		out[0] = makeOk(makeOwn(h));
	});
	httpTypes->functions["[method]outgoing-request.method"] = makeFn([&self](auto args, auto out) {
		auto it = self.requests.find(handleOf(args[0]));
		out[0] = makeVariant(0);
		if (it != self.requests.end()) {
			if (it->second.method == "POST") out[0] = makeVariant(2);
			else if (it->second.method == "PUT") out[0] = makeVariant(3);
			else if (it->second.method == "DELETE") out[0] = makeVariant(4);
			else if (it->second.method != "GET") out[0] = makeVariant(9, makeString(it->second.method));
		}
	});
	httpTypes->functions["[method]outgoing-request.set-method"] = makeFn([&self](auto args, auto out) {
		auto it = self.requests.find(handleOf(args[0]));
		if (it == self.requests.end()) { out[0] = makeErr(); return; }
		it->second.method = httpMethodString(args[1]);
		out[0] = makeOk();
	});
	httpTypes->functions["[method]outgoing-request.path-with-query"] = makeFn([&self](auto args, auto out) {
		auto it = self.requests.find(handleOf(args[0]));
		out[0] = it != self.requests.end() ? makeSome(makeString(it->second.pathWithQuery)) : makeNone();
	});
	httpTypes->functions["[method]outgoing-request.set-path-with-query"] = makeFn([&self](auto args, auto out) {
		auto it = self.requests.find(handleOf(args[0]));
		if (it == self.requests.end()) { out[0] = makeErr(); return; }
		it->second.pathWithQuery = (args[1].hasValue && !args[1].elements.empty()) ? args[1].elements[0].string : "/";
		out[0] = makeOk();
	});
	httpTypes->functions["[method]outgoing-request.scheme"] = makeFn([&self](auto args, auto out) {
		auto it = self.requests.find(handleOf(args[0]));
		if (it == self.requests.end()) { out[0] = makeNone(); return; }
		out[0] = makeSome(it->second.scheme == "https" ? makeVariant(1) : makeVariant(0));
	});
	httpTypes->functions["[method]outgoing-request.set-scheme"] = makeFn([&self](auto args, auto out) {
		auto it = self.requests.find(handleOf(args[0]));
		if (it == self.requests.end()) { out[0] = makeErr(); return; }
		it->second.scheme = (args[1].hasValue && !args[1].elements.empty()) ? httpSchemeString(args[1].elements[0]) : "http";
		out[0] = makeOk();
	});
	httpTypes->functions["[method]outgoing-request.authority"] = makeFn([&self](auto args, auto out) {
		auto it = self.requests.find(handleOf(args[0]));
		out[0] = (it != self.requests.end() && !it->second.authority.empty()) ? makeSome(makeString(it->second.authority)) : makeNone();
	});
	httpTypes->functions["[method]outgoing-request.set-authority"] = makeFn([&self](auto args, auto out) {
		auto it = self.requests.find(handleOf(args[0]));
		if (it == self.requests.end()) { out[0] = makeErr(); return; }
		it->second.authority = (args[1].hasValue && !args[1].elements.empty()) ? args[1].elements[0].string : "";
		out[0] = makeOk();
	});
	httpTypes->functions["[method]outgoing-request.headers"] = makeFn([&self](auto args, auto out) {
		auto it = self.requests.find(handleOf(args[0]));
		out[0] = makeOwn(it != self.requests.end() ? it->second.headersHandle : 0u);
	});
	httpTypes->functions["[constructor]request-options"] = makeFn([&self](auto, auto out) {
		const std::uint32_t h = self.alloc(); self.requestOptions[h] = {}; out[0] = makeOwn(h);
	});
	httpTypes->functions["[method]request-options.connect-timeout"] = makeFn([&self](auto args, auto out) {
		auto it = self.requestOptions.find(handleOf(args[0]));
		out[0] = (it != self.requestOptions.end() && it->second.connectTimeoutNs) ? makeSome(makeU64(*it->second.connectTimeoutNs)) : makeNone();
	});
	httpTypes->functions["[method]request-options.set-connect-timeout"] = makeFn([&self](auto args, auto out) {
		auto it = self.requestOptions.find(handleOf(args[0]));
		if (it == self.requestOptions.end()) { out[0] = makeErr(); return; }
		it->second.connectTimeoutNs = args[1].hasValue && !args[1].elements.empty() ? std::optional<std::uint64_t>(args[1].elements[0].u64) : std::nullopt;
		out[0] = makeOk();
	});
	httpTypes->functions["[method]request-options.first-byte-timeout"] = makeFn([&self](auto args, auto out) {
		auto it = self.requestOptions.find(handleOf(args[0]));
		out[0] = (it != self.requestOptions.end() && it->second.firstByteTimeoutNs) ? makeSome(makeU64(*it->second.firstByteTimeoutNs)) : makeNone();
	});
	httpTypes->functions["[method]request-options.set-first-byte-timeout"] = makeFn([&self](auto args, auto out) {
		auto it = self.requestOptions.find(handleOf(args[0]));
		if (it == self.requestOptions.end()) { out[0] = makeErr(); return; }
		it->second.firstByteTimeoutNs = args[1].hasValue && !args[1].elements.empty() ? std::optional<std::uint64_t>(args[1].elements[0].u64) : std::nullopt;
		out[0] = makeOk();
	});
	httpTypes->functions["[method]request-options.between-bytes-timeout"] = makeFn([&self](auto args, auto out) {
		auto it = self.requestOptions.find(handleOf(args[0]));
		out[0] = (it != self.requestOptions.end() && it->second.betweenBytesTimeoutNs) ? makeSome(makeU64(*it->second.betweenBytesTimeoutNs)) : makeNone();
	});
	httpTypes->functions["[method]request-options.set-between-bytes-timeout"] = makeFn([&self](auto args, auto out) {
		auto it = self.requestOptions.find(handleOf(args[0]));
		if (it == self.requestOptions.end()) { out[0] = makeErr(); return; }
		it->second.betweenBytesTimeoutNs = args[1].hasValue && !args[1].elements.empty() ? std::optional<std::uint64_t>(args[1].elements[0].u64) : std::nullopt;
		out[0] = makeOk();
	});
	httpTypes->functions["[method]future-trailers.subscribe"] = makeFn([&self](auto, auto out) {
		out[0] = makeOwn(self.makeReadyPollable());
	});
	httpTypes->functions["[method]future-trailers.get"] = makeFn([&self](auto args, auto out) {
		auto it = self.futureTrailers.find(handleOf(args[0]));
		if (it == self.futureTrailers.end()) { out[0] = makeNone(); return; }
		if (it->second.consumed) { out[0] = makeSome(makeErr(makeU8(0))); return; }
		it->second.consumed = true;
		out[0] = makeSome(makeOk(makeOk(makeNone())));
	});
	httpTypes->functions["[method]incoming-body.stream"] = makeFn([&self](auto args, auto out) {
		auto it = self.incomingBodies.find(handleOf(args[0]));
		if (it == self.incomingBodies.end()) { out[0] = makeErr(makeU8(0)); return; }
		const std::uint32_t h = self.alloc();
		Impl::InputStreamState st; st.kind = Impl::InputStreamState::Kind::Memory; st.memory = std::move(it->second);
		self.incomingBodies.erase(it);
		self.inStreams.emplace(h, std::move(st));
		out[0] = makeOk(makeOwn(h));
	});
	httpTypes->functions["[static]incoming-body.finish"] = makeFn([&self](auto args, auto out) {
		self.incomingBodies.erase(handleOf(args[0]));
		const std::uint32_t h = self.alloc();
		self.futureTrailers.emplace(h, Impl::FutureTrailersState { false });
		out[0] = makeOwn(h);
	});
	httpTypes->functions["[method]incoming-response.status"] = makeFn([&self](auto args, auto out) {
		auto it = self.responses.find(handleOf(args[0]));
		out[0] = makeU16(it != self.responses.end() ? it->second.status : 0);
	});
	httpTypes->functions["[method]incoming-response.headers"] = makeFn([&self](auto args, auto out) {
		auto it = self.responses.find(handleOf(args[0]));
		out[0] = makeOwn(it != self.responses.end() ? it->second.headersHandle : 0u);
	});
	httpTypes->functions["[method]incoming-response.consume"] = makeFn([&self](auto args, auto out) {
		auto it = self.responses.find(handleOf(args[0]));
		if (it == self.responses.end() || it->second.bodyTaken) { out[0] = makeErr(makeU8(0)); return; }
		it->second.bodyTaken = true;
		const std::uint32_t h = self.alloc();
		self.incomingBodies.emplace(h, std::move(it->second.body));
		out[0] = makeOk(makeOwn(h));
	});
	httpTypes->functions["[method]future-incoming-response.subscribe"] = makeFn([&self](auto, auto out) {
		out[0] = makeOwn(self.makeReadyPollable());
	});
	httpTypes->functions["[method]future-incoming-response.get"] = makeFn([&self](auto args, auto out) {
		auto it = self.futureResponses.find(handleOf(args[0]));
		if (it == self.futureResponses.end()) { out[0] = makeNone(); return; }
		if (it->second.consumed) { out[0] = makeSome(makeErr(makeU8(0))); return; }
		it->second.consumed = true;
		const WasiHttpResult& res = it->second.result;
		if (res.error != WasiError::Success) {
			const std::uint32_t errTag = res.error == WasiError::Access ? 6u : (res.error == WasiError::NameUnresolvable ? 0u : 1u);
			std::optional<CV> payload;
			if (errTag == 0u) payload = makeSome(makeString(res.errorDetail));
			out[0] = makeSome(makeOk(makeErr(makeVariant(errTag, payload))));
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
		const std::uint32_t rh = self.alloc();
		self.responses.emplace(rh, Impl::ResponseState { res.status, fh, res.body, false });
		out[0] = makeSome(makeOk(makeOk(makeOwn(rh))));
	});
	registerWithAliases(imports, "wasi:http/types", "http-types", httpTypes);

	auto httpOut = std::make_shared<WASM::ComponentInstanceValue>();
	httpOut->functions["handle"] = makeFn([&self](auto args, auto out) {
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
		if (it->second.body) req.body = *it->second.body;
		if (auto fit = self.fields.find(it->second.headersHandle); fit != self.fields.end()) {
			for (const auto& [k, v] : fit->second.entries) {
				req.headers.emplace_back(k, std::string(reinterpret_cast<const char*>(v.data()), v.size()));
			}
		}
		const WasiHttpResult res = self.core.httpRequest(req);
		if (res.error == WasiError::Access) {
			out[0] = makeErr(makeVariant(6)); // HTTP-request-denied
			return;
		}
		const std::uint32_t futH = self.alloc();
		self.futureResponses.emplace(futH, Impl::FutureResponseState { res, false });
		out[0] = makeOk(makeOwn(futH));
	});
	registerWithAliases(imports, "wasi:http/outgoing-handler", "outgoing-handler", httpOut);
}

} // namespace Mh::Scripting::Wasm
