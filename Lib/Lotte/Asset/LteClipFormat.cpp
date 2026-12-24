#include <Lotte/Asset/LteClipFormat.hpp>
#include <cmath>
#include <unordered_map>

namespace Lotte {
namespace Asset {

namespace {

/// @brief Whether a key's scalar values and weights are all finite.
bool finiteKey(const ClipKey& key) noexcept
{
	for (const float value : key.value) {
		if (!std::isfinite(value))
			return false;
	}
	for (const float weight : key.weights) {
		if (!std::isfinite(weight))
			return false;
	}
	return true;
}

/// @brief The value components one key of @p track carries.
std::uint32_t trackComponents(const ClipTrack& track) noexcept
{
	if (track.path != ClipPath::Weights)
		return clipPathComponents(track.path);
	return track.keys.empty() ? 0u : static_cast<std::uint32_t>(track.keys.front().weights.size());
}

/// @brief The record's own consistency rules; the reader and the writer share them.
/// @return An empty string when the record is valid, otherwise the first violation.
std::string invalidReason(const ClipRecord& record)
{
	if (record.name.empty())
		return "the clip has no name";
	if (!std::isfinite(record.duration) || record.duration < 0.0f)
		return "the clip's duration is negative or not finite";
	if (record.tracks.size() > ClipTrackLimit)
		return "the clip lists more tracks than the record allows";
	if (record.notifies.size() > ClipNotifyLimit)
		return "the clip lists more notifies than the record allows";
	for (const ClipTrack& track : record.tracks) {
		if (track.target.empty())
			return "a track names no target";
		if (static_cast<std::uint8_t>(track.path) > static_cast<std::uint8_t>(ClipPath::Weights))
			return "a track names an unknown path";
		if (static_cast<std::uint8_t>(track.interpolation)
			> static_cast<std::uint8_t>(ClipInterpolation::Linear))
			return "a track names an unknown interpolation";
		if (track.keys.empty())
			return "track '" + track.target + "' has no keys";
		if (track.keys.size() > ClipKeyLimit)
			return "track '" + track.target + "' has more keys than the record allows";
		const std::uint32_t components = trackComponents(track);
		if (track.path == ClipPath::Weights && components == 0)
			return "a weights track has empty key vectors";
		float previous = 0.0f;
		for (std::size_t index = 0; index < track.keys.size(); ++index) {
			const ClipKey& key = track.keys[index];
			if (!std::isfinite(key.time) || key.time < 0.0f)
				return "a key of '" + track.target + "' has a negative or non-finite time";
			if (index != 0 && key.time < previous)
				return "the keys of '" + track.target + "' are not monotonic";
			previous = key.time;
			if (!finiteKey(key))
				return "a key of '" + track.target + "' is not finite";
			if (track.path == ClipPath::Weights) {
				if (key.weights.size() != components)
					return "the weight vectors of '" + track.target + "' differ in length";
			} else if (!key.weights.empty()) {
				return "the scalar track '" + track.target + "' carries a weight vector";
			}
		}
	}
	for (const AnimationNotify& notify : record.notifies) {
		if (notify.name.empty())
			return "a notify has no name";
		if (!std::isfinite(notify.normalisedTime) || notify.normalisedTime < 0.0f
			|| notify.normalisedTime > 1.0f)
			return "notify '" + notify.name + "' is outside [0, 1]";
	}
	return {};
}

} // namespace

RecordWriteResult writeClipRecord(Elv::Io::Device& device, const ClipRecord& record)
{
	RecordWriteResult result;
	if (!device.isValid()) {
		result.status = RecordStatus::DeviceError;
		result.message = "the device is not open";
		return result;
	}
	if (std::string reason = invalidReason(record); !reason.empty()) {
		result.status = RecordStatus::BadLayout;
		result.message = std::move(reason);
		return result;
	}

	// The target table is interned in first-appearance order, so two tracks on one joint share
	// one name.
	std::vector<std::string> targets;
	std::unordered_map<std::string, std::uint32_t> targetIndex;
	std::vector<std::uint32_t> trackTargets;
	trackTargets.reserve(record.tracks.size());
	for (const ClipTrack& track : record.tracks) {
		const auto found = targetIndex.find(track.target);
		if (found != targetIndex.end()) {
			trackTargets.push_back(found->second);
			continue;
		}
		if (targets.size() >= ClipTargetLimit) {
			result.status = RecordStatus::BadLayout;
			result.message = "the clip names more targets than the record allows";
			return result;
		}
		const std::uint32_t index = static_cast<std::uint32_t>(targets.size());
		targetIndex.emplace(track.target, index);
		targets.push_back(track.target);
		trackTargets.push_back(index);
	}

	RecordStream stream(device);
	writeRecordHeader(stream, ClipFileMagic, ClipFileMajor, ClipFileMinor);
	writeRecordString(stream, record.name);
	stream << record.duration;
	stream << static_cast<std::uint32_t>(targets.size());
	for (const std::string& target : targets)
		writeRecordString(stream, target);
	stream << static_cast<std::uint32_t>(record.tracks.size());
	for (std::size_t index = 0; index < record.tracks.size(); ++index) {
		const ClipTrack& track = record.tracks[index];
		const std::uint32_t components = trackComponents(track);
		stream << trackTargets[index] << static_cast<std::uint8_t>(track.path)
			   << static_cast<std::uint8_t>(track.interpolation) << components
			   << static_cast<std::uint32_t>(track.keys.size());
		for (const ClipKey& key : track.keys)
			stream << key.time;
		for (const ClipKey& key : track.keys) {
			for (std::size_t lane = 0; lane < components; ++lane) {
				stream << (track.path == ClipPath::Weights ? key.weights[lane] : key.value[lane]);
			}
		}
	}
	stream << static_cast<std::uint32_t>(record.notifies.size());
	for (const AnimationNotify& notify : record.notifies) {
		writeRecordString(stream, notify.name);
		stream << notify.normalisedTime;
	}
	if (!device.flush()) {
		result.status = RecordStatus::DeviceError;
		result.message = "the device refused the flush";
	}
	return result;
}

ClipReadResult readClipRecord(Elv::Io::Device& device)
{
	ClipReadResult result;
	const auto fail = [&result](RecordStatus status, std::string message) {
		result.status = status;
		result.message = std::move(message);
		result.record.reset();
		return result;
	};
	if (!device.isValid())
		return fail(RecordStatus::DeviceError, "the device is not open");

	RecordStream stream(device);
	RecordHeader header;
	std::string message;
	if (const RecordStatus status = readRecordHeader(stream, ClipFileMagic, ClipFileMajor, header,
													 message);
		status != RecordStatus::Ok)
		return fail(status, std::move(message));

	ClipRecord record;
	if (const RecordStatus status = readRecordString(stream, record.name, message);
		status != RecordStatus::Ok)
		return fail(status, std::move(message));
	stream >> record.duration;

	std::uint32_t targetCount = 0;
	if (const RecordStatus status = readRecordCount(stream, targetCount, ClipTargetLimit, 4u,
													"targets", message);
		status != RecordStatus::Ok)
		return fail(status, std::move(message));
	std::vector<std::string> targets(targetCount);
	for (std::string& target : targets) {
		if (const RecordStatus status = readRecordString(stream, target, message);
			status != RecordStatus::Ok)
			return fail(status, std::move(message));
	}

	std::uint32_t trackCount = 0;
	if (const RecordStatus status = readRecordCount(stream, trackCount, ClipTrackLimit, 16u,
													"tracks", message);
		status != RecordStatus::Ok)
		return fail(status, std::move(message));
	record.tracks.reserve(trackCount);
	for (std::uint32_t index = 0; index < trackCount; ++index) {
		std::uint32_t target = 0;
		std::uint8_t path = 0;
		std::uint8_t interpolation = 0;
		std::uint32_t componentsPerKey = 0;
		std::uint32_t keyCount = 0;
		stream >> target >> path >> interpolation >> componentsPerKey >> keyCount;
		if (target >= targets.size())
			return fail(RecordStatus::BadLayout, "a track names a target outside the target table");
		if (path > static_cast<std::uint8_t>(ClipPath::Weights))
			return fail(RecordStatus::BadLayout, "a track names an unknown path");
		if (interpolation > static_cast<std::uint8_t>(ClipInterpolation::Linear))
			return fail(RecordStatus::BadLayout, "a track names an unknown interpolation");
		if (keyCount == 0 || keyCount > ClipKeyLimit)
			return fail(RecordStatus::BadLayout, "a track's key count is outside the record's limit");
		const ClipPath trackPath = static_cast<ClipPath>(path);
		if (trackPath != ClipPath::Weights
			&& componentsPerKey != clipPathComponents(trackPath))
			return fail(RecordStatus::BadLayout,
						"a track's componentsPerKey disagrees with its path");
		if (trackPath == ClipPath::Weights && componentsPerKey == 0)
			return fail(RecordStatus::BadLayout, "a weights track declares no components");
		if (static_cast<std::uint64_t>(keyCount) * componentsPerKey * sizeof(float)
			> RecordPayloadLimit)
			return fail(RecordStatus::BadLayout, "a track's value payload is implausibly large");

		ClipTrack track;
		track.target = targets[target];
		track.path = trackPath;
		track.interpolation = static_cast<ClipInterpolation>(interpolation);
		track.keys.resize(keyCount);
		for (ClipKey& key : track.keys)
			stream >> key.time;
		for (ClipKey& key : track.keys) {
			if (trackPath == ClipPath::Weights)
				key.weights.resize(componentsPerKey);
			for (std::uint32_t lane = 0; lane < componentsPerKey; ++lane) {
				float value = 0.0f;
				stream >> value;
				if (trackPath == ClipPath::Weights)
					key.weights[lane] = value;
				else if (lane < key.value.size())
					key.value[lane] = value;
			}
		}
		record.tracks.push_back(std::move(track));
	}

	std::uint32_t notifyCount = 0;
	if (const RecordStatus status = readRecordCount(stream, notifyCount, ClipNotifyLimit, 4u,
													"notifies", message);
		status != RecordStatus::Ok)
		return fail(status, std::move(message));
	record.notifies.reserve(notifyCount);
	for (std::uint32_t index = 0; index < notifyCount; ++index) {
		AnimationNotify notify;
		if (const RecordStatus status = readRecordString(stream, notify.name, message);
			status != RecordStatus::Ok)
			return fail(status, std::move(message));
		stream >> notify.normalisedTime;
		record.notifies.push_back(std::move(notify));
	}

	if (std::string reason = invalidReason(record); !reason.empty())
		return fail(RecordStatus::BadLayout, std::move(reason));
	result.record = std::move(record);
	return result;
}

} // namespace Asset
} // namespace Lotte
