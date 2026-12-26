#ifndef MH_SCRIPTING_QUICKJS_JSBINDINGCOMMON_HPP
#define MH_SCRIPTING_QUICKJS_JSBINDINGCOMMON_HPP
/**
 * @file JsBindingCommon.hpp
 * @brief QuickJS-independent binding primitives shared by `JsUtil.hpp` and `JsBindingRuntime.hpp`.
 *
 * Keeping enum/flag descriptors, lock policies and type-erased scoped connections in a
 * standalone header lets the direct-QuickJS runtime (`JsBindingRuntime.hpp`) reuse the
 * exact same C++ contracts as the legacy compatibility helpers (`JsUtil.hpp`) without
 * pulling in deprecated `Compat/JsCompat.hpp`.
 */
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <concepts>
#include <cstdint>
#include <functional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace Mh::Scripting {

/**
 * @brief One named entry mapping a script string/integer to a C++ enum value.
 * @tparam E Enumeration type.
 */
template <typename E>
struct EnumEntry {
	/** @brief Canonical script spelling of the enumerator. */
	const char* name = nullptr;
	/** @brief Corresponding C++ enumerator value. */
	E value{};
};

/**
 * @brief Declarative lookup table for converting an enum between script and C++.
 * @tparam E Enumeration type.
 */
template <typename E>
struct EnumDescriptor {
	static_assert(std::is_enum_v<E>, "EnumDescriptor requires an enum type");

	/** @brief Non-owning view over the enumerator table. */
	std::span<const EnumEntry<E>> entries{};
	/** @brief Human-readable type name used in validation errors. */
	const char* typeName = "enum";

	/**
	 * @brief Converts an enumerator value to its canonical script string name.
	 * @param value C++ enumerator to look up.
	 * @return Matching canonical name.
	 * @throws std::invalid_argument When @p value is not present in @ref entries.
	 */
	std::string_view toString(E value) const
	{
		for (const auto& entry : entries) {
			if (entry.value == value) {
				return entry.name ? std::string_view(entry.name) : std::string_view();
			}
		}
		throw std::invalid_argument(std::string("Unknown value for ") + typeName);
	}

	/**
	 * @brief Parses a canonical script string name into a C++ enumerator.
	 * @param name Script string spelling.
	 * @return Matching C++ enumerator.
	 * @throws std::invalid_argument When @p name is not present in @ref entries.
	 */
	E fromString(std::string_view name) const
	{
		for (const auto& entry : entries) {
			if (entry.name != nullptr && name == entry.name) {
				return entry.value;
			}
		}
		throw std::invalid_argument(std::string("Unknown ") + typeName + " value '" + std::string(name) + "'");
	}

	/**
	 * @brief Parses an integer value into a validated C++ enumerator.
	 * @param raw Integer value received from script.
	 * @return Matching C++ enumerator.
	 * @throws std::invalid_argument When @p raw is not present in @ref entries.
	 */
	E fromInteger(std::int64_t raw) const
	{
		for (const auto& entry : entries) {
			if (static_cast<std::int64_t>(entry.value) == raw) {
				return entry.value;
			}
		}
		throw std::invalid_argument(std::string("Out-of-range integer for ") + typeName);
	}
};

/**
 * @brief Opt-in trait binding an enum type @p E to a static @ref EnumDescriptor.
 * @tparam E Enumeration type.
 */
template <typename E>
struct EnumTraits {
	/** @brief Set to true in a specialization that provides `static const EnumDescriptor<E>& descriptor()`. */
	static constexpr bool enabled = false;
};

/**
 * @brief One named bitmask entry mapping a script flag name to a C++ bit value.
 * @tparam E Enumeration or integral bitmask type.
 */
template <typename E>
struct FlagEntry {
	/** @brief Canonical script spelling of the flag bit. */
	const char* name = nullptr;
	/** @brief Bitmask value associated with @ref name. */
	E bit{};
};

/**
 * @brief Declarative lookup table for converting a bitflag type between script and C++.
 * @tparam E Enumeration or integral bitmask type.
 */
template <typename E>
struct FlagsDescriptor {
	static_assert(std::is_enum_v<E> || std::is_unsigned_v<E>, "FlagsDescriptor requires an enum or unsigned integral type");

	/** @brief Non-owning view over the flag-bit table. */
	std::span<const FlagEntry<E>> entries{};
	/** @brief Human-readable type name used in validation errors. */
	const char* typeName = "flags";

	/**
	 * @brief Extracts the unsigned numeric bitmask from @p value.
	 * @param value Flag combination.
	 * @return Raw bitmask bits.
	 */
	static constexpr std::uint64_t toMask(E value) noexcept
	{
		if constexpr (std::is_enum_v<E>) {
			return static_cast<std::uint64_t>(static_cast<std::underlying_type_t<E>>(value));
		} else {
			return static_cast<std::uint64_t>(value);
		}
	}

	/**
	 * @brief Converts a raw unsigned bitmask into @p E.
	 * @param mask Raw bitmask bits.
	 * @return Typed flag value.
	 */
	static constexpr E fromMask(std::uint64_t mask) noexcept
	{
		if constexpr (std::is_enum_v<E>) {
			return static_cast<E>(static_cast<std::underlying_type_t<E>>(mask));
		} else {
			return static_cast<E>(mask);
		}
	}

	/**
	 * @brief Lists the canonical names of all bits currently set in @p value.
	 * @param value Flag combination to expand.
	 * @return Ordered vector of active flag names.
	 */
	std::vector<std::string> toNames(E value) const
	{
		const std::uint64_t mask = toMask(value);
		std::vector<std::string> result;
		for (const auto& entry : entries) {
			const std::uint64_t bit = toMask(entry.bit);
			if (entry.name != nullptr && bit != 0 && (mask & bit) == bit) {
				result.emplace_back(entry.name);
			}
		}
		return result;
	}

	/**
	 * @brief Combines a list of canonical flag names into a typed bitmask.
	 * @param names Flag names to OR together.
	 * @return Combined flag value.
	 * @throws std::invalid_argument When any entry in @p names is unknown.
	 */
	E fromNames(const std::vector<std::string>& names) const
	{
		std::uint64_t mask = 0;
		for (const auto& name : names) {
			bool matched = false;
			for (const auto& entry : entries) {
				if (entry.name != nullptr && name == entry.name) {
					mask |= toMask(entry.bit);
					matched = true;
					break;
				}
			}
			if (!matched) {
				throw std::invalid_argument(std::string("Unknown ") + typeName + " flag '" + name + "'");
			}
		}
		return fromMask(mask);
	}
};

/**
 * @brief Opt-in trait binding a bitflag type @p E to a static @ref FlagsDescriptor.
 * @tparam E Enumeration or unsigned bitmask type.
 */
template <typename E>
struct FlagsTraits {
	/** @brief Set to true in a specialization that provides `static const FlagsDescriptor<E>& descriptor()`. */
	static constexpr bool enabled = false;
};

/**
 * @brief Default zero-cost lock policy for calls that require no external synchronisation.
 */
struct NoLockPolicy {
	/** @brief Empty scoped guard type. */
	struct Guard {};

	/**
	 * @brief Acquires no lock.
	 * @return Empty guard instance.
	 */
	static Guard acquire() noexcept { return {}; }
};

/**
 * @brief Concept satisfied by RAII lock policies passed to scripting trampolines.
 * @tparam P Candidate lock policy type.
 */
template <typename P>
concept LockPolicyLike = requires {
	typename P::Guard;
	{ P::acquire() } -> std::same_as<typename P::Guard>;
};

/**
 * @brief Move-only, type-erased RAII wrapper around an `Elv::Util::Connection` plus teardown hook.
 *
 * `Elv::Util::Connection::disconnect()` marks a slot record inert without erasing its
 * lambda immediately. The optional @p onDisconnect hook lets a scripting wrapper release
 * rooted `JSValue` handles deterministically during `.dispose()` or context teardown even
 * when the C++ `Elv::Util::Signal` outlives the script runtime.
 */
class AnyScopedConnection {
public:
	/** @brief Creates an empty inert connection. */
	AnyScopedConnection() = default;

	/**
	 * @brief Adopts a typed signal connection and an optional teardown callback.
	 * @tparam Args Argument types carried by the signal.
	 * @param connection Signal connection to cancel.
	 * @param onDisconnect Optional idempotent cleanup callback invoked right after disconnecting.
	 */
	template <typename... Args>
	explicit AnyScopedConnection(Elv::Util::Connection<Args...> connection,
								 std::function<void()> onDisconnect = {})
		: disconnectFn_([conn = std::move(connection), cleanup = std::move(onDisconnect)]() mutable {
			  conn.disconnect();
			  if (cleanup) {
				  auto fn = std::move(cleanup);
				  fn();
			  }
		  })
	{
	}

	/**
	 * @brief Wraps an arbitrary teardown callback as a scoped handle.
	 * @param onDisconnect Cleanup callback invoked once on disconnect or destruction.
	 */
	explicit AnyScopedConnection(std::function<void()> onDisconnect)
		: disconnectFn_(std::move(onDisconnect))
	{
	}

	/** @brief Disconnects and runs the cleanup hook if still active. */
	~AnyScopedConnection() { disconnect(); }

	AnyScopedConnection(const AnyScopedConnection&) = delete;
	AnyScopedConnection& operator=(const AnyScopedConnection&) = delete;

	/**
	 * @brief Transfers ownership of another scoped connection.
	 * @param other Source connection, left inert.
	 */
	AnyScopedConnection(AnyScopedConnection&& other) noexcept
		: disconnectFn_(std::move(other.disconnectFn_))
	{
		other.disconnectFn_ = nullptr;
	}

	/**
	 * @brief Disconnects any held connection and takes ownership of @p other.
	 * @param other Source connection, left inert.
	 * @return Reference to `*this`.
	 */
	AnyScopedConnection& operator=(AnyScopedConnection&& other) noexcept
	{
		if (this != &other) {
			disconnect();
			disconnectFn_ = std::move(other.disconnectFn_);
			other.disconnectFn_ = nullptr;
		}
		return *this;
	}

	/** @brief Cancels the subscription and invokes the teardown hook exactly once. */
	void disconnect() noexcept
	{
		if (disconnectFn_) {
			auto fn = std::move(disconnectFn_);
			disconnectFn_ = nullptr;
			try {
				fn();
			} catch (...) {
			}
		}
	}

	/**
	 * @brief Reports whether this handle still owns an active connection.
	 * @return True before @ref disconnect() has run.
	 */
	bool active() const noexcept { return static_cast<bool>(disconnectFn_); }

private:
	std::function<void()> disconnectFn_;
};

/**
 * @brief Owning collection of @ref AnyScopedConnection handles for one script wrapper.
 */
class ConnectionBag {
public:
	/** @brief Creates an empty connection bag. */
	ConnectionBag() = default;
	/** @brief Disconnects every held connection. */
	~ConnectionBag() { disconnectAll(); }

	ConnectionBag(const ConnectionBag&) = delete;
	ConnectionBag& operator=(const ConnectionBag&) = delete;
	ConnectionBag(ConnectionBag&&) noexcept = default;
	ConnectionBag& operator=(ConnectionBag&&) noexcept = default;

	/**
	 * @brief Stores an already-wrapped scoped connection.
	 * @param connection Move-only connection to adopt.
	 */
	void add(AnyScopedConnection connection)
	{
		connections_.push_back(std::move(connection));
	}

	/**
	 * @brief Stores a typed signal connection with an optional teardown callback.
	 * @tparam Args Argument types carried by the signal.
	 * @param connection Signal connection to track.
	 * @param onDisconnect Optional cleanup callback run when disconnecting.
	 */
	template <typename... Args>
	void add(Elv::Util::Connection<Args...> connection, std::function<void()> onDisconnect = {})
	{
		connections_.emplace_back(std::move(connection), std::move(onDisconnect));
	}

	/** @brief Disconnects and clears every tracked connection. */
	void disconnectAll() noexcept
	{
		for (auto& conn : connections_) {
			conn.disconnect();
		}
		connections_.clear();
	}

	/**
	 * @brief Returns the number of tracked connections.
	 * @return Connection count.
	 */
	std::size_t size() const noexcept { return connections_.size(); }

	/**
	 * @brief Returns true when no connections are held.
	 * @return True if @ref size() is zero.
	 */
	bool empty() const noexcept { return connections_.empty(); }

private:
	std::vector<AnyScopedConnection> connections_;
};

} // namespace Mh::Scripting

#endif // MH_SCRIPTING_QUICKJS_JSBINDINGCOMMON_HPP
