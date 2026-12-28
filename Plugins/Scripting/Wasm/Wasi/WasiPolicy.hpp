#ifndef MH_SCRIPTING_WASM_WASI_POLICY_HPP
#define MH_SCRIPTING_WASM_WASI_POLICY_HPP
/**
 * @file WasiPolicy.hpp
 * @brief Sandboxing policies, opt-in terminal sink, and configuration for WASI 0.1/0.2/0.3.
 *
 * Security defaults (deny-by-default):
 * - **Filesystem**: Only a validated `PhysFS::System` is accepted (`requirePhysFs`).
 *   Guests can only access explicitly configured `WasiPreopen` roots; path traversal
 *   and OS escape are rejected unconditionally.
 * - **Networking**: All DNS, TCP, UDP, and HTTP operations are denied unless explicitly
 *   whitelisted via `WasiNetworkPolicy`. Both hostname and resolved IP address are
 *   checked to defend against DNS rebinding.
 * - **Terminal I/O**: Disabled when `WasiConfig::terminalSink` is null. Embedders opt
 *   in by supplying a concrete `WasiTerminalSink` (for example `WasiBufferTerminalSink`).
 */
#include <Elvavena/Io/ElvIoSystem.hpp>
#include <Scripting/ScriptingLib.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Mh::Scripting::Wasm {

/**
 * @brief Abstract opt-in terminal/stdio sink provided by the C++ embedder.
 *
 * When @ref WasiConfig::terminalSink is null, stdin/stdout/stderr and all
 * `wasi:cli/terminal-*` queries behave as disabled without touching host stdio.
 */
class MH_SCRIPTING_API WasiTerminalSink {
public:
	virtual ~WasiTerminalSink() = default;

	/** @brief Reads up to @p dst.size() bytes from stdin; returns byte count (0 on EOF). */
	virtual std::size_t readStdin(std::span<std::byte> dst) = 0;
	/** @brief Writes bytes to stdout; returns byte count written. */
	virtual std::size_t writeStdout(std::span<const std::byte> data) = 0;
	/** @brief Writes bytes to stderr; returns byte count written. */
	virtual std::size_t writeStderr(std::span<const std::byte> data) = 0;
	/** @brief Flushes buffered stdout output. */
	virtual void flushStdout() {}
	/** @brief Flushes buffered stderr output. */
	virtual void flushStderr() {}
	/** @brief True when stdin should report itself as an interactive terminal. */
	virtual bool isStdinTty() const noexcept { return false; }
	/** @brief True when stdout should report itself as an interactive terminal. */
	virtual bool isStdoutTty() const noexcept { return false; }
	/** @brief True when stderr should report itself as an interactive terminal. */
	virtual bool isStderrTty() const noexcept { return false; }
};

/**
 * @brief Thread-safe in-memory @ref WasiTerminalSink for tests, consoles, and UI logs.
 */
class MH_SCRIPTING_API WasiBufferTerminalSink final : public WasiTerminalSink {
public:
	/** @brief Replaces queued stdin bytes and resets read cursor to zero. */
	void setStdinData(std::string data);
	/** @brief Appends bytes to the queued stdin stream. */
	void appendStdinData(std::string_view data);
	/** @brief Configures whether stdin/stdout/stderr advertise TTY handles. */
	void setTty(bool stdinTty, bool stdoutTty, bool stderrTty) noexcept;

	/** @brief Returns all captured stdout bytes. */
	std::string stdoutString() const;
	/** @brief Returns all captured stderr bytes. */
	std::string stderrString() const;
	/** @brief Clears captured stdout and stderr buffers. */
	void clearOutputs();

	std::size_t readStdin(std::span<std::byte> dst) override;
	std::size_t writeStdout(std::span<const std::byte> data) override;
	std::size_t writeStderr(std::span<const std::byte> data) override;
	void flushStdout() override;
	void flushStderr() override;
	bool isStdinTty() const noexcept override { return stdinTty_; }
	bool isStdoutTty() const noexcept override { return stdoutTty_; }
	bool isStderrTty() const noexcept override { return stderrTty_; }

private:
	mutable std::mutex mutex_;
	std::string stdinBuffer_;
	std::size_t stdinCursor_ = 0;
	std::string stdoutBuffer_;
	std::string stderrBuffer_;
	bool stdinTty_ = false;
	bool stdoutTty_ = false;
	bool stderrTty_ = false;
};

/** @brief One explicit network allow-list entry in @ref WasiNetworkPolicy. */
struct WasiNetworkRule {
	/**
	 * @brief Hostname, wildcard suffix (`*.example.com`), IP literal, or CIDR (`127.0.0.0/8`, `::1/128`).
	 */
	std::string hostOrCidr;
	std::uint16_t portMin = 0;     ///< Inclusive minimum port (`0..65535`).
	std::uint16_t portMax = 65535; ///< Inclusive maximum port (`0..65535`).
	bool allowTcpConnect = false;
	bool allowTcpListen = false;
	bool allowUdpSend = false;
	bool allowUdpBind = false;
	bool allowHttp = false;
};

/**
 * @brief Deny-by-default network whitelist enforced across WASI 0.1, 0.2, and 0.3.
 */
class MH_SCRIPTING_API WasiNetworkPolicy {
public:
	WasiNetworkPolicy() = default;

	/** @brief Adds an explicit allow rule. */
	void addRule(WasiNetworkRule rule);
	/** @brief Explicitly allows DNS resolution for a hostname or wildcard pattern. */
	void allowDnsHost(std::string pattern);
	/** @brief Globally toggles DNS resolution permission (still defaults to false). */
	void setAllowDns(bool enabled) noexcept { allowDnsAll_ = enabled; }
	/** @brief Sets maximum concurrently open guest sockets (default 32). */
	void setMaxSockets(std::size_t limit) noexcept { maxSockets_ = limit; }
	/** @brief Returns maximum concurrently open guest sockets. */
	std::size_t maxSockets() const noexcept { return maxSockets_; }

	/** @brief Convenience helper allowing loopback TCP connect/listen on `[portMin, portMax]`. */
	void allowLoopbackTcp(std::uint16_t portMin = 1, std::uint16_t portMax = 65535,
						  bool allowListen = true);
	/** @brief Convenience helper allowing loopback UDP send/bind on `[portMin, portMax]`. */
	void allowLoopbackUdp(std::uint16_t portMin = 1, std::uint16_t portMax = 65535,
						  bool allowBind = true);
	/** @brief Convenience helper allowing loopback HTTP/HTTPS requests on `[portMin, portMax]`. */
	void allowLoopbackHttp(std::uint16_t portMin = 1, std::uint16_t portMax = 65535);

	/** @brief True when DNS lookup of @p host is explicitly allowed. */
	bool canResolveHost(std::string_view host) const;
	/** @brief True when TCP connect to (@p hostOrIp, @p port) is allowed. */
	bool canConnectTcp(std::string_view hostOrIp, std::uint16_t port) const;
	/** @brief True when TCP bind/listen on (@p hostOrIp, @p port) is allowed. */
	bool canListenTcp(std::string_view hostOrIp, std::uint16_t port) const;
	/** @brief True when UDP send to (@p hostOrIp, @p port) is allowed. */
	bool canSendUdp(std::string_view hostOrIp, std::uint16_t port) const;
	/** @brief True when UDP bind on (@p hostOrIp, @p port) is allowed. */
	bool canBindUdp(std::string_view hostOrIp, std::uint16_t port) const;
	/** @brief True when HTTP/HTTPS request to (@p host, @p port) is allowed. */
	bool canSendHttp(std::string_view host, std::uint16_t port) const;

	/** @brief Removes all rules and resets DNS allowance to deny-all. */
	void clear() noexcept;
	/** @brief True when no rules and no DNS permissions are configured. */
	bool isDenyAll() const noexcept { return rules_.empty() && dnsHosts_.empty() && !allowDnsAll_; }

private:
	static bool matchesHostOrCidr(std::string_view pattern, std::string_view candidate);
	bool checkRule(std::string_view hostOrIp, std::uint16_t port,
				   bool (WasiNetworkRule::*flag)) const;

	std::vector<WasiNetworkRule> rules_;
	std::vector<std::string> dnsHosts_;
	bool allowDnsAll_ = false;
	std::size_t maxSockets_ = 32;
};

/** @brief Maps a guest preopened directory path onto a PhysFS virtual root. */
struct WasiPreopen {
	std::string guestPath = "/"; ///< Guest-visible preopen path (e.g. `"/"`, `"/data"`).
	std::string physFsRoot = "/"; ///< PhysFS root directory (e.g. `"/"`, `"/game"`).
	bool readOnly = true;         ///< When true, mutations inside this preopen fail with ReadOnly.
};

/** @brief Complete configuration for a @ref WasiHostCore instance. */
struct WasiConfig {
	/** @brief PhysFS-backed filesystem (`requirePhysFs` enforced when non-null). */
	Elv::Io::System* fileSystem = nullptr;
	/** @brief Explicitly exposed preopened PhysFS directories. */
	std::vector<WasiPreopen> preopens;
	/** @brief Deny-by-default networking allow-list. */
	WasiNetworkPolicy networkPolicy;
	/** @brief Opt-in terminal sink; null disables stdin/stdout/stderr and terminal APIs. */
	std::shared_ptr<WasiTerminalSink> terminalSink;
	/** @brief Command-line arguments exposed via `args_get` / `wasi:cli/environment`. */
	std::vector<std::string> args;
	/** @brief Environment variables exposed via `environ_get` / `wasi:cli/environment`. */
	std::vector<std::pair<std::string, std::string>> env;
	/** @brief Optional initial working directory reported by `initial-cwd`. */
	std::optional<std::string> initialCwd;
	/** @brief Optional callback invoked when guest calls `proc_exit` / `wasi:cli/exit`. */
	std::function<void(std::int32_t)> onExit;
	/** @brief Optional deterministic monotonic clock override (nanoseconds). */
	std::function<std::uint64_t()> monotonicClockNow;
	/** @brief Optional deterministic wall clock override (`{seconds, nanoseconds}`). */
	std::function<std::pair<std::uint64_t, std::uint32_t>()> wallClockNow;
	/** @brief Optional deterministic CSPRNG byte filler override for unit tests. */
	std::function<void(std::span<std::byte>)> randomBytesOverride;
};

} // namespace Mh::Scripting::Wasm

#endif // MH_SCRIPTING_WASM_WASI_POLICY_HPP
