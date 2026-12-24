#include <Lotte/Asset/LteVisemeFormat.hpp>
#include <algorithm>
#include <cmath>
#include <unordered_set>
#include <utility>

namespace Lotte {
namespace Asset {

namespace {

/// @brief The vocabulary index of @p viseme, or -1 when the track does not list it.
std::int32_t vocabularyIndex(const VisemeTrack& track, std::string_view viseme) noexcept
{
	for (std::size_t index = 0; index < track.vocabulary.size(); ++index) {
		if (track.vocabulary[index] == viseme)
			return static_cast<std::int32_t>(index);
	}
	return -1;
}

/// @brief The record's own consistency rules; the reader and the writer share them.
/// @return An empty string when the track is valid, otherwise the first violation.
std::string invalidReason(const VisemeTrack& track)
{
	if (track.name.empty())
		return "the track has no name";
	if (!std::isfinite(track.duration) || track.duration < 0.0f)
		return "the track's duration is negative or not finite";
	if (track.vocabulary.size() > VisemeVocabularyLimit)
		return "the track lists more visemes than the record allows";
	std::unordered_set<std::string> names;
	names.reserve(track.vocabulary.size());
	for (const std::string& viseme : track.vocabulary) {
		if (viseme.empty())
			return "the vocabulary has an empty viseme name";
		if (!names.insert(viseme).second)
			return "two vocabulary entries share the name '" + viseme + "'";
	}
	if (track.keys.size() > VisemeKeyLimit)
		return "the track lists more keys than the record allows";
	float previous = 0.0f;
	for (std::size_t index = 0; index < track.keys.size(); ++index) {
		const VisemeKey& key = track.keys[index];
		if (!std::isfinite(key.time) || key.time < 0.0f)
			return "a key has a negative or non-finite time";
		if (index != 0 && key.time < previous)
			return "the keys are not monotonic in time";
		previous = key.time;
		if (vocabularyIndex(track, key.viseme) < 0) {
			return "a key names the viseme '" + key.viseme
				+ "', which the vocabulary does not list";
		}
		if (!std::isfinite(key.amount) || key.amount < 0.0f || key.amount > 1.0f)
			return "a key has an amount outside [0, 1]";
	}
	return {};
}

} // namespace

RecordWriteResult writeVisemeTrack(Elv::Io::Device& device, const VisemeTrack& track)
{
	RecordWriteResult result;
	if (!device.isValid()) {
		result.status = RecordStatus::DeviceError;
		result.message = "the device is not open";
		return result;
	}
	if (std::string reason = invalidReason(track); !reason.empty()) {
		result.status = RecordStatus::BadLayout;
		result.message = std::move(reason);
		return result;
	}
	RecordStream stream(device);
	writeRecordHeader(stream, VisemeFileMagic, VisemeFileMajor, VisemeFileMinor);
	writeRecordString(stream, track.name);
	writeRecordString(stream, track.audioAsset);
	stream << track.duration;
	stream << static_cast<std::uint32_t>(track.vocabulary.size());
	for (const std::string& viseme : track.vocabulary)
		writeRecordString(stream, viseme);
	stream << static_cast<std::uint32_t>(track.keys.size());
	for (const VisemeKey& key : track.keys) {
		const auto index = static_cast<std::uint16_t>(vocabularyIndex(track, key.viseme));
		stream << key.time << index << key.amount;
	}
	if (!device.flush()) {
		result.status = RecordStatus::DeviceError;
		result.message = "the device refused the flush";
	}
	return result;
}

VisemeTrackReadResult readVisemeTrack(Elv::Io::Device& device)
{
	VisemeTrackReadResult result;
	const auto fail = [&result](RecordStatus status, std::string message) {
		result.status = status;
		result.message = std::move(message);
		result.track.reset();
		return result;
	};
	if (!device.isValid())
		return fail(RecordStatus::DeviceError, "the device is not open");

	RecordStream stream(device);
	RecordHeader header;
	std::string message;
	if (const RecordStatus status = readRecordHeader(stream, VisemeFileMagic, VisemeFileMajor,
													 header, message);
		status != RecordStatus::Ok)
		return fail(status, std::move(message));

	VisemeTrack track;
	if (const RecordStatus status = readRecordString(stream, track.name, message);
		status != RecordStatus::Ok)
		return fail(status, std::move(message));
	if (const RecordStatus status = readRecordString(stream, track.audioAsset, message);
		status != RecordStatus::Ok)
		return fail(status, std::move(message));
	stream >> track.duration;

	std::uint32_t visemeCount = 0;
	if (const RecordStatus status = readRecordCount(stream, visemeCount, VisemeVocabularyLimit, 4u,
													"visemes", message);
		status != RecordStatus::Ok)
		return fail(status, std::move(message));
	track.vocabulary.resize(visemeCount);
	for (std::string& viseme : track.vocabulary) {
		if (const RecordStatus status = readRecordString(stream, viseme, message);
			status != RecordStatus::Ok)
			return fail(status, std::move(message));
	}

	std::uint32_t keyCount = 0;
	if (const RecordStatus status = readRecordCount(stream, keyCount, VisemeKeyLimit, 10u, "keys",
													message);
		status != RecordStatus::Ok)
		return fail(status, std::move(message));
	track.keys.reserve(keyCount);
	for (std::uint32_t index = 0; index < keyCount; ++index) {
		VisemeKey key;
		std::uint16_t viseme = 0;
		stream >> key.time >> viseme >> key.amount;
		if (viseme >= track.vocabulary.size())
			return fail(RecordStatus::BadLayout, "a key names a viseme outside the vocabulary");
		key.viseme = track.vocabulary[viseme];
		track.keys.push_back(std::move(key));
	}

	if (std::string reason = invalidReason(track); !reason.empty())
		return fail(RecordStatus::BadLayout, std::move(reason));
	result.track = std::move(track);
	return result;
}

ClipRecord expandVisemeTrack(const VisemeTrack& track, const VisemeMap& map,
							 const Gfx::MorphTargetSet& morphs, std::string clipName)
{
	ClipRecord clip;
	clip.name = clipName.empty() ? track.name : std::move(clipName);
	clip.duration = track.duration;
	if (track.keys.empty() || morphs.targetCount() == 0)
		return clip;

	// One `Weights` track whose vector is the morph set's target order: a viseme's sparse
	// binding is scattered into it and scaled by the key's amount. A viseme the map does not
	// name, or a target name the set does not have, contributes nothing and is not an error.
	const std::span<const Gfx::MorphTarget> targets = morphs.targets();
	ClipTrack weights;
	weights.target = map.face;
	weights.path = ClipPath::Weights;
	weights.interpolation = ClipInterpolation::Linear;
	weights.keys.reserve(track.keys.size());
	for (const VisemeKey& key : track.keys) {
		ClipKey converted;
		converted.time = key.time;
		converted.weights.assign(targets.size(), 0.0f);
		if (const VisemeBinding* binding = map.find(key.viseme); binding != nullptr) {
			for (const VisemeWeight& weight : binding->weights) {
				for (std::size_t target = 0; target < targets.size(); ++target) {
					if (targets[target].name == weight.target) {
						converted.weights[target] += key.amount * weight.weight;
						break;
					}
				}
			}
		}
		weights.keys.push_back(std::move(converted));
	}
	if (weights.keys.back().time > clip.duration)
		clip.duration = weights.keys.back().time;

	// A `.lvis` key names one viseme: expanded, a shape is at full strength inside its cue and
	// zero outside it, so the weight would cut in and out in a single 40 ms hop. A light
	// `[0.15, 0.70, 0.15]` blur across keys (zero outside the clip, so a clip still starts and
	// ends at rest) gives every shape a shoulder in the key before and after it - and the blur
	// only wins where the original value was lower, so a local maximum keeps its own height:
	// a one-key vowel is not flattened to half strength and a lip closure is reached by 15 % of
	// its neighbours rather than 25 %.
	constexpr float kNeighbour = 0.15f;
	constexpr float kCentre = 1.0f - 2.0f * kNeighbour;
	constexpr std::size_t kBlurKeys = 3;
	if (weights.keys.size() >= kBlurKeys) {
		std::vector<std::vector<float>> source;
		source.reserve(weights.keys.size());
		for (const ClipKey& key : weights.keys)
			source.push_back(key.weights);
		const std::vector<float> zero(targets.size(), 0.0f);
		for (std::size_t index = 0; index < source.size(); ++index) {
			const std::vector<float>& previous = index > 0 ? source[index - 1] : zero;
			const std::vector<float>& next = index + 1 < source.size() ? source[index + 1] : zero;
			for (std::size_t target = 0; target < source[index].size(); ++target) {
				const float blurred = kCentre * source[index][target]
					+ kNeighbour * (previous[target] + next[target]);
				weights.keys[index].weights[target] = std::max(source[index][target], blurred);
			}
		}
	}
	clip.tracks.push_back(std::move(weights));
	return clip;
}

} // namespace Asset
} // namespace Lotte
