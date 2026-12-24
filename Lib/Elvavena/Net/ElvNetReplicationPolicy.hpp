#ifndef ELVNETREPLICATIONPOLICY_HPP
#define ELVNETREPLICATIONPOLICY_HPP
/**
 * @file ElvNetReplicationPolicy.hpp
 * @brief Replication roles/authority, per-connection budget scheduling and bunch coalescing.
 *
 * `RoleTable` stores the local/remote role and owner of each replicated entity and answers whether
 * an RPC may be sent for it. `ReplicationScheduler` orders candidate entities (spawned first,
 * then priority, then starvation, then input order) and admits them while the byte budget lasts;
 * starved candidates gain starvation so they win ties on later ticks. `BunchCoalescer` packs
 * queued updates into bunches of one reliability without reordering them and rejects an update
 * larger than a bunch up front.
 */
#include <Elvavena/Net/ElvNetId.hpp>
#include <Elvavena/Net/ElvNetRpc.hpp>
#include <Elvavena/Net/ElvNetTypes.hpp>
#include <Elvavena/Util/Core/ElvUtilGlobals.hpp>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace Elv {
namespace Net {

/** @brief Role of one entity on one side of the connection. */
enum class ReplicationRole : std::uint8_t {
	None,            ///< Not replicated.
	SimulatedProxy,  ///< Remote entity simulated from snapshots.
	AutonomousProxy, ///< Locally predicted entity the sender owns.
	Authority        ///< Authoritative instance (the server).
};

/// @brief Stable lower-case name of a role; the inverse of @ref parseReplicationRole.
[[nodiscard]] MH_UTIL_API std::string_view replicationRoleName(ReplicationRole role) noexcept;
/// @brief Parses a role name; false when unknown.
[[nodiscard]] MH_UTIL_API bool parseReplicationRole(std::string_view name,
ReplicationRole& role) noexcept;

/** @brief Roles and owner recorded for one entity. */
struct RoleAssignment {
	NetId entity {};                        ///< Entity identifier.
	ReplicationRole localRole = ReplicationRole::None;  ///< This process's role.
ReplicationRole remoteRole = ReplicationRole::None; ///< The other process's role.
	PeerId owner = InvalidPeer;             ///< Peer that owns the entity, or @ref InvalidPeer.
};

/** @brief Per-entity role table with RPC authority checks. */
class RoleTable {
public:
	/// @brief Records the roles and owner of @p entity (replaces an older assignment).
	void assign(NetId entity, ReplicationRole localRole, ReplicationRole remoteRole,
PeerId owner = InvalidPeer);
	/// @brief Removes an entity; false when unknown.
	bool remove(NetId entity) noexcept;
	/// @brief Assignment of @p entity, or null.
	[[nodiscard]] const RoleAssignment* find(NetId entity) const noexcept;
	/// @brief Local role of @p entity (`None` when unknown).
	[[nodiscard]] ReplicationRole localRole(NetId entity) const noexcept;
	/// @brief Remote role of @p entity (`None` when unknown).
	[[nodiscard]] ReplicationRole remoteRole(NetId entity) const noexcept;
	/// @brief True when the local role is `Authority`.
	[[nodiscard]] bool isAuthority(NetId entity) const noexcept;

	/**
	 * @brief Whether an RPC for @p entity may be sent.
	 * @param entity Entity the RPC targets.
	 * @param target Audience of the call.
	 * @param sender Peer sending the call.
	 * @param server True when the sender process is the server.
	 * @return On the server: the entity must be assigned with local role `Authority`. On a client:
	 *         the sender must be the owner, the remote role must be `Authority` and the target must
	 *         be @ref RpcTarget::Server.
	 */
	[[nodiscard]] bool maySendRpc(NetId entity, RpcTarget target, PeerId sender,
bool server) const noexcept;
	/// @brief Number of assigned entities.
	[[nodiscard]] std::size_t size() const noexcept { return roles_.size(); }

private:
	std::unordered_map<NetId, RoleAssignment, NetIdHash> roles_;
};

/** @brief One entity the server may replicate this tick. */
struct ReplicaCandidate {
	NetId entity {};       ///< Entity identifier.
	float priority = 0.0f; ///< Higher replicates first.
	std::size_t bytes = 0; ///< Encoded update size in bytes.
	bool spawned = false;  ///< Newly spawned entity: gets the first chance.
	bool reliable = false; ///< Reliable update (ordering hint for callers).
};

/** @brief Outcome of one @ref ReplicationScheduler::schedule call. */
struct ScheduleResult {
	std::vector<NetId> scheduled; ///< Admitted entities, in send order.
	std::vector<NetId> starved;   ///< Candidates left out by the byte budget.
	std::size_t bytesUsed = 0;    ///< Sum of admitted candidate sizes.
};

/** @brief Per-connection byte budget with priority/spawn order and starvation fairness. */
class ReplicationScheduler {
public:
	/// @brief Creates a scheduler with a per-tick byte budget.
	explicit ReplicationScheduler(std::size_t budgetBytes = 1400) noexcept
		: budget_(budgetBytes) {}
	/// @brief Orders candidates and admits them while the budget lasts.
	[[nodiscard]] ScheduleResult schedule(std::span<const ReplicaCandidate> candidates);
	/// @brief Current starvation counter of @p entity (ticks waited).
	[[nodiscard]] std::uint32_t starvation(NetId entity) const noexcept;
	/// @brief Drops all starvation state.
	void clear() noexcept { starvation_.clear(); }
	/// @brief The configured byte budget.
	[[nodiscard]] std::size_t budget() const noexcept { return budget_; }

private:
	std::size_t budget_ = 1400;
	std::unordered_map<NetId, std::uint32_t, NetIdHash> starvation_;
};

/** @brief One queued update handed to @ref BunchCoalescer. */
struct ReplicationUpdate {
	NetId entity {};                 ///< Replicated entity.
	bool reliable = true;            ///< Reliable or unreliable channel.
	std::vector<std::byte> payload;  ///< Encoded update.
};

/** @brief One packed bunch: consecutive updates of one reliability. */
struct Bunch {
	bool reliable = true;        ///< Channel the bunch belongs to.
	std::vector<std::byte> bytes; ///< Concatenated payloads in queue order.
	std::vector<NetId> entities; ///< Entities in the same order as @ref bytes.
};

/** @brief Packs queued updates into bunches without reordering them. */
class BunchCoalescer {
public:
	/// @brief Creates a coalescer whose bunches may hold at most @p maxBunchBytes bytes.
	explicit BunchCoalescer(std::size_t maxBunchBytes = 1400) noexcept
		: maxBytes_(maxBunchBytes) {}
	/// @brief Queues one update; false when its payload exceeds the bunch limit.
	[[nodiscard]] bool push(ReplicationUpdate update);
	/// @brief Packs and clears the queue; order is preserved inside and across bunches.
	[[nodiscard]] std::vector<Bunch> pack();
	/// @brief Drops all queued updates.
	void clear() noexcept;
	/// @brief Bytes currently queued.
	[[nodiscard]] std::size_t pendingBytes() const noexcept { return pendingBytes_; }
	/// @brief Updates currently queued.
	[[nodiscard]] std::size_t pendingCount() const noexcept { return updates_.size(); }
	/// @brief Maximum bytes in one bunch.
	[[nodiscard]] std::size_t maxBunchBytes() const noexcept { return maxBytes_; }

private:
	std::size_t maxBytes_ = 1400;
	std::size_t pendingBytes_ = 0;
	std::vector<ReplicationUpdate> updates_;
};

} // namespace Net
} // namespace Elv
#endif // ELVNETREPLICATIONPOLICY_HPP
