#include <Scripting/Wasm/Wasi/WasiPolicy.hpp>

#include <Elvavena/Util/Core/ElvStringUtil.hpp>
#include <Euphemy/Io/EuphSocket.hpp>

#include <algorithm>
#include <array>
#include <cstring>

namespace Mh::Scripting::Wasm {

namespace {

std::optional<std::array<std::uint8_t, 4>> parseIpv4(std::string_view text)
{
	std::array<std::uint8_t, 4> bytes {};
	int part = 0;
	int value = 0;
	bool hasDigit = false;
	for (std::size_t i = 0; i <= text.size(); ++i) {
		const char ch = i < text.size() ? text[i] : '.';
		if (ch >= '0' && ch <= '9') {
			value = value * 10 + (ch - '0');
			if (value > 255) {
				return std::nullopt;
			}
			hasDigit = true;
		} else if (ch == '.') {
			if (!hasDigit || part >= 4) {
				return std::nullopt;
			}
			bytes[static_cast<std::size_t>(part++)] = static_cast<std::uint8_t>(value);
			value = 0;
			hasDigit = false;
		} else {
			return std::nullopt;
		}
	}
	return part == 4 ? std::optional<std::array<std::uint8_t, 4>>(bytes) : std::nullopt;
}

std::optional<std::array<std::uint8_t, 16>> parseIpv6(std::string_view text)
{
	const std::string str(text);
	in6_addr addr {};
	if (inet_pton(AF_INET6, str.c_str(), &addr) != 1) {
		return std::nullopt;
	}
	std::array<std::uint8_t, 16> bytes {};
	std::memcpy(bytes.data(), &addr, 16);
	return bytes;
}

bool matchCidr(std::span<const std::uint8_t> addr,
			   std::span<const std::uint8_t> net,
			   int prefixLen)
{
	if (addr.size() != net.size() || prefixLen < 0 || prefixLen > static_cast<int>(addr.size() * 8)) {
		return false;
	}
	const int fullBytes = prefixLen / 8;
	const int remBits = prefixLen % 8;
	for (int i = 0; i < fullBytes; ++i) {
		if (addr[static_cast<std::size_t>(i)] != net[static_cast<std::size_t>(i)]) {
			return false;
		}
	}
	if (remBits > 0) {
		const auto mask = static_cast<std::uint8_t>(0xFFu << (8 - remBits));
		if ((addr[static_cast<std::size_t>(fullBytes)] & mask)
			!= (net[static_cast<std::size_t>(fullBytes)] & mask)) {
			return false;
		}
	}
	return true;
}

std::string_view stripBrackets(std::string_view host) noexcept
{
	if (host.size() >= 2 && host.front() == '[' && host.back() == ']') {
		return host.substr(1, host.size() - 2);
	}
	return host;
}

} // namespace

// ---------------------------------------------------------------------------
// WasiBufferTerminalSink
// ---------------------------------------------------------------------------

void WasiBufferTerminalSink::setStdinData(std::string data)
{
	std::lock_guard<std::mutex> lock(mutex_);
	stdinBuffer_ = std::move(data);
	stdinCursor_ = 0;
}

void WasiBufferTerminalSink::appendStdinData(std::string_view data)
{
	std::lock_guard<std::mutex> lock(mutex_);
	stdinBuffer_.append(data);
}

void WasiBufferTerminalSink::setTty(bool stdinTty, bool stdoutTty, bool stderrTty) noexcept
{
	stdinTty_ = stdinTty;
	stdoutTty_ = stdoutTty;
	stderrTty_ = stderrTty;
}

std::string WasiBufferTerminalSink::stdoutString() const
{
	std::lock_guard<std::mutex> lock(mutex_);
	return stdoutBuffer_;
}

std::string WasiBufferTerminalSink::stderrString() const
{
	std::lock_guard<std::mutex> lock(mutex_);
	return stderrBuffer_;
}

void WasiBufferTerminalSink::clearOutputs()
{
	std::lock_guard<std::mutex> lock(mutex_);
	stdoutBuffer_.clear();
	stderrBuffer_.clear();
}

std::size_t WasiBufferTerminalSink::readStdin(std::span<std::byte> dst)
{
	std::lock_guard<std::mutex> lock(mutex_);
	if (stdinCursor_ >= stdinBuffer_.size() || dst.empty()) {
		return 0;
	}
	const std::size_t avail = stdinBuffer_.size() - stdinCursor_;
	const std::size_t count = std::min(avail, dst.size());
	std::memcpy(dst.data(), stdinBuffer_.data() + stdinCursor_, count);
	stdinCursor_ += count;
	return count;
}

std::size_t WasiBufferTerminalSink::writeStdout(std::span<const std::byte> data)
{
	std::lock_guard<std::mutex> lock(mutex_);
	stdoutBuffer_.append(reinterpret_cast<const char*>(data.data()), data.size());
	return data.size();
}

std::size_t WasiBufferTerminalSink::writeStderr(std::span<const std::byte> data)
{
	std::lock_guard<std::mutex> lock(mutex_);
	stderrBuffer_.append(reinterpret_cast<const char*>(data.data()), data.size());
	return data.size();
}

void WasiBufferTerminalSink::flushStdout() {}
void WasiBufferTerminalSink::flushStderr() {}

// ---------------------------------------------------------------------------
// WasiNetworkPolicy
// ---------------------------------------------------------------------------

void WasiNetworkPolicy::addRule(WasiNetworkRule rule)
{
	rules_.push_back(std::move(rule));
}

void WasiNetworkPolicy::allowDnsHost(std::string pattern)
{
	dnsHosts_.push_back(std::move(pattern));
}

void WasiNetworkPolicy::allowLoopbackTcp(std::uint16_t portMin, std::uint16_t portMax,
										 bool allowListen)
{
	WasiNetworkRule v4;
	v4.hostOrCidr = "127.0.0.0/8";
	v4.portMin = portMin;
	v4.portMax = portMax;
	v4.allowTcpConnect = true;
	v4.allowTcpListen = allowListen;
	addRule(v4);

	WasiNetworkRule v6;
	v6.hostOrCidr = "::1/128";
	v6.portMin = portMin;
	v6.portMax = portMax;
	v6.allowTcpConnect = true;
	v6.allowTcpListen = allowListen;
	addRule(v6);

	WasiNetworkRule name;
	name.hostOrCidr = "localhost";
	name.portMin = portMin;
	name.portMax = portMax;
	name.allowTcpConnect = true;
	name.allowTcpListen = allowListen;
	addRule(name);
}

void WasiNetworkPolicy::allowLoopbackUdp(std::uint16_t portMin, std::uint16_t portMax,
										 bool allowBind)
{
	WasiNetworkRule v4;
	v4.hostOrCidr = "127.0.0.0/8";
	v4.portMin = portMin;
	v4.portMax = portMax;
	v4.allowUdpSend = true;
	v4.allowUdpBind = allowBind;
	addRule(v4);

	WasiNetworkRule v6;
	v6.hostOrCidr = "::1/128";
	v6.portMin = portMin;
	v6.portMax = portMax;
	v6.allowUdpSend = true;
	v6.allowUdpBind = allowBind;
	addRule(v6);

	WasiNetworkRule name;
	name.hostOrCidr = "localhost";
	name.portMin = portMin;
	name.portMax = portMax;
	name.allowUdpSend = true;
	name.allowUdpBind = allowBind;
	addRule(name);
}

void WasiNetworkPolicy::allowLoopbackHttp(std::uint16_t portMin, std::uint16_t portMax)
{
	WasiNetworkRule v4;
	v4.hostOrCidr = "127.0.0.0/8";
	v4.portMin = portMin;
	v4.portMax = portMax;
	v4.allowHttp = true;
	v4.allowTcpConnect = true;
	addRule(v4);

	WasiNetworkRule v6;
	v6.hostOrCidr = "::1/128";
	v6.portMin = portMin;
	v6.portMax = portMax;
	v6.allowHttp = true;
	v6.allowTcpConnect = true;
	addRule(v6);

	WasiNetworkRule name;
	name.hostOrCidr = "localhost";
	name.portMin = portMin;
	name.portMax = portMax;
	name.allowHttp = true;
	name.allowTcpConnect = true;
	addRule(name);
	allowDnsHost("localhost");
}

bool WasiNetworkPolicy::matchesHostOrCidr(std::string_view rawPattern, std::string_view rawCandidate)
{
	const std::string_view pattern = stripBrackets(rawPattern);
	const std::string_view candidate = stripBrackets(rawCandidate);
	if (pattern.empty() || candidate.empty()) {
		return false;
	}
	if (pattern == "*") {
		return true;
	}
	// CIDR check.
	if (const std::size_t slash = pattern.find('/'); slash != std::string_view::npos) {
		const std::string_view netPart = pattern.substr(0, slash);
		const std::string_view prefixPart = pattern.substr(slash + 1);
		int prefixLen = 0;
		for (char ch : prefixPart) {
			if (ch < '0' || ch > '9') {
				return false;
			}
			prefixLen = prefixLen * 10 + (ch - '0');
		}
		if (auto net4 = parseIpv4(netPart)) {
			if (auto cand4 = parseIpv4(candidate)) {
				return matchCidr(*cand4, *net4, prefixLen);
			}
			return false;
		}
		if (auto net6 = parseIpv6(netPart)) {
			if (auto cand6 = parseIpv6(candidate)) {
				return matchCidr(*cand6, *net6, prefixLen);
			}
			return false;
		}
		return false;
	}
	// Exact IPv4/IPv6 literal equality.
	if (auto p4 = parseIpv4(pattern)) {
		if (auto c4 = parseIpv4(candidate)) {
			return *p4 == *c4;
		}
	}
	if (auto p6 = parseIpv6(pattern)) {
		if (auto c6 = parseIpv6(candidate)) {
			return *p6 == *c6;
		}
	}
	// Wildcard DNS suffix: `*.example.com`.
	if (pattern.size() > 2 && pattern[0] == '*' && pattern[1] == '.') {
		const std::string_view suffix = pattern.substr(1); // `.example.com`
		if (candidate.size() > suffix.size()) {
			const std::string_view tail = candidate.substr(candidate.size() - suffix.size());
			return Elv::Util::equalsIgnoreCaseAscii(tail, suffix);
		}
		return false;
	}
	return Elv::Util::equalsIgnoreCaseAscii(pattern, candidate);
}

bool WasiNetworkPolicy::checkRule(std::string_view hostOrIp, std::uint16_t port,
								  bool (WasiNetworkRule::*flag)) const
{
	for (const WasiNetworkRule& rule : rules_) {
		if (!(rule.*flag)) {
			continue;
		}
		if (port < rule.portMin || port > rule.portMax) {
			continue;
		}
		if (matchesHostOrCidr(rule.hostOrCidr, hostOrIp)) {
			return true;
		}
	}
	return false;
}

bool WasiNetworkPolicy::canResolveHost(std::string_view host) const
{
	if (allowDnsAll_) {
		return true;
	}
	for (const std::string& pattern : dnsHosts_) {
		if (matchesHostOrCidr(pattern, host)) {
			return true;
		}
	}
	// Also treat explicit non-wildcard host rules as DNS-resolvable.
	for (const WasiNetworkRule& rule : rules_) {
		if (matchesHostOrCidr(rule.hostOrCidr, host)) {
			return true;
		}
	}
	return false;
}

bool WasiNetworkPolicy::canConnectTcp(std::string_view hostOrIp, std::uint16_t port) const
{
	return checkRule(hostOrIp, port, &WasiNetworkRule::allowTcpConnect);
}

bool WasiNetworkPolicy::canListenTcp(std::string_view hostOrIp, std::uint16_t port) const
{
	return checkRule(hostOrIp, port, &WasiNetworkRule::allowTcpListen);
}

bool WasiNetworkPolicy::canSendUdp(std::string_view hostOrIp, std::uint16_t port) const
{
	return checkRule(hostOrIp, port, &WasiNetworkRule::allowUdpSend);
}

bool WasiNetworkPolicy::canBindUdp(std::string_view hostOrIp, std::uint16_t port) const
{
	return checkRule(hostOrIp, port, &WasiNetworkRule::allowUdpBind);
}

bool WasiNetworkPolicy::canSendHttp(std::string_view host, std::uint16_t port) const
{
	return checkRule(host, port, &WasiNetworkRule::allowHttp);
}

void WasiNetworkPolicy::clear() noexcept
{
	rules_.clear();
	dnsHosts_.clear();
	allowDnsAll_ = false;
}

} // namespace Mh::Scripting::Wasm
