#include <Elvavena/Net/ElvNetReplicationPolicy.hpp>
#include <algorithm>

namespace Elv {
namespace Net {

std::string_view replicationRoleName(ReplicationRole role) noexcept
{
	switch (role) {
	case ReplicationRole::None: return "none";
	case ReplicationRole::SimulatedProxy: return "simulatedproxy";
	case ReplicationRole::AutonomousProxy: return "autonomousproxy";
	case ReplicationRole::Authority: return "authority";
	}
	return "none";
}

bool parseReplicationRole(std::string_view name, ReplicationRole& role) noexcept
{
	for (const ReplicationRole candidate : { ReplicationRole::None, ReplicationRole::SimulatedProxy,
 ReplicationRole::AutonomousProxy, ReplicationRole::Authority }) {
		if (replicationRoleName(candidate) == name) {
			role = candidate;
			return true;
		}
	}
	return false;
}

void RoleTable::assign(NetId entity, ReplicationRole localRole, ReplicationRole remoteRole,
PeerId owner)
{
	RoleAssignment assignment;
	assignment.entity = entity;
	assignment.localRole = localRole;
	assignment.remoteRole = remoteRole;
	assignment.owner = owner;
	roles_[entity] = assignment;
}

bool RoleTable::remove(NetId entity) noexcept { return roles_.erase(entity) != 0; }

const RoleAssignment* RoleTable::find(NetId entity) const noexcept
{
	const auto found = roles_.find(entity);
	return found == roles_.end() ? nullptr : &found->second;
}

ReplicationRole RoleTable::localRole(NetId entity) const noexcept
{
	const RoleAssignment* assignment = find(entity);
	return assignment == nullptr ? ReplicationRole::None : assignment->localRole;
}

ReplicationRole RoleTable::remoteRole(NetId entity) const noexcept
{
	const RoleAssignment* assignment = find(entity);
	return assignment == nullptr ? ReplicationRole::None : assignment->remoteRole;
}

bool RoleTable::isAuthority(NetId entity) const noexcept
{
	return localRole(entity) == ReplicationRole::Authority;
}

bool RoleTable::maySendRpc(NetId entity, RpcTarget target, PeerId sender, bool server) const noexcept
{
	const RoleAssignment* assignment = find(entity);
	if (assignment == nullptr)
		return false;
	if (server)
		return assignment->localRole == ReplicationRole::Authority;
	return assignment->owner == sender
		&& assignment->remoteRole == ReplicationRole::Authority
		&& target == RpcTarget::Server;
}

std::uint32_t ReplicationScheduler::starvation(NetId entity) const noexcept
{
	const auto found = starvation_.find(entity);
	return found == starvation_.end() ? 0u : found->second;
}

ScheduleResult ReplicationScheduler::schedule(std::span<const ReplicaCandidate> candidates)
{
	struct Item {
		std::size_t index = 0;
		const ReplicaCandidate* candidate = nullptr;
		std::uint32_t starvation = 0;
	};
	std::vector<Item> items;
	items.reserve(candidates.size());
	for (std::size_t index = 0; index < candidates.size(); ++index)
		items.push_back(Item { index, &candidates[index], starvation(candidates[index].entity) });
	std::stable_sort(items.begin(), items.end(), [](const Item& left, const Item& right) {
		if (left.candidate->spawned != right.candidate->spawned)
			return left.candidate->spawned;
		if (left.candidate->priority != right.candidate->priority)
			return left.candidate->priority > right.candidate->priority;
		if (left.starvation != right.starvation)
			return left.starvation > right.starvation;
		return left.index < right.index;
	});
	ScheduleResult result;
	for (const Item& item : items) {
		const ReplicaCandidate& candidate = *item.candidate;
		if (result.bytesUsed + candidate.bytes <= budget_) {
			result.bytesUsed += candidate.bytes;
			result.scheduled.push_back(candidate.entity);
			starvation_[candidate.entity] = 0u;
		} else {
			result.starved.push_back(candidate.entity);
			starvation_[candidate.entity] = item.starvation + 1u;
		}
	}
	return result;
}

bool BunchCoalescer::push(ReplicationUpdate update)
{
	if (update.payload.size() > maxBytes_)
		return false;
	pendingBytes_ += update.payload.size();
	updates_.push_back(std::move(update));
	return true;
}

std::vector<Bunch> BunchCoalescer::pack()
{
	std::vector<Bunch> bunches;
	for (ReplicationUpdate& update : updates_) {
		if (bunches.empty() || bunches.back().reliable != update.reliable
			|| bunches.back().bytes.size() + update.payload.size() > maxBytes_) {
			Bunch bunch;
			bunch.reliable = update.reliable;
			bunches.push_back(std::move(bunch));
		}
		Bunch& bunch = bunches.back();
		bunch.bytes.insert(bunch.bytes.end(), update.payload.begin(), update.payload.end());
		bunch.entities.push_back(update.entity);
	}
	updates_.clear();
	pendingBytes_ = 0;
	return bunches;
}

void BunchCoalescer::clear() noexcept
{
	updates_.clear();
	pendingBytes_ = 0;
}

} // namespace Net
} // namespace Elv
