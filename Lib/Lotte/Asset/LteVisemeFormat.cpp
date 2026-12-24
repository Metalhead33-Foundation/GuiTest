#include <Lotte/Asset/LteVisemeFormat.hpp>
#include <utility>

namespace Lotte {
namespace Asset {

namespace {

/// @brief What the draft entry points report until the layout is frozen.
constexpr const char* kDraftMessage
	= "the .lvis record is a draft (docs/ASSET_PIPELINE.md §2.4): this entry point is not "
	  "written yet";

} // namespace

VisemeTrackReadResult readVisemeTrack(Elv::Io::Device& device)
{
	(void)device;
	//! TODO: read the header through readRecordHeader(stream, VisemeFileMagic, VisemeFileMajor),
	//! then the field list in this header, validating the vocabulary count and the key times.
	VisemeTrackReadResult result;
	result.status = RecordStatus::NotImplemented;
	result.message = kDraftMessage;
	return result;
}

RecordWriteResult writeVisemeTrack(Elv::Io::Device& device, const VisemeTrack& track)
{
	(void)device;
	(void)track;
	//! TODO: validate the track (monotonic times, amounts in [0, 1], vocabulary within
	//! VisemeVocabularyLimit, every key's viseme in the vocabulary), then write the fields.
	RecordWriteResult result;
	result.status = RecordStatus::NotImplemented;
	result.message = kDraftMessage;
	return result;
}

ClipRecord expandVisemeTrack(const VisemeTrack& track, const VisemeMap& map,
							 const Gfx::MorphTargetSet& morphs, std::string clipName)
{
	(void)map;
	(void)morphs;
	//! TODO: scatter each viseme key's map binding into a `morphs.targetCount()`-sized weight
	//! vector (`ClipKey::weights`), the amount times each mapped weight, into one
	//! `ClipPath::Weights` track with `ClipInterpolation::Linear`. Returning an empty clip is
	//! deliberate: a half-expanded face would animate wrong rather than not animate.
	ClipRecord clip;
	clip.name = clipName.empty() ? track.name : std::move(clipName);
	return clip;
}

} // namespace Asset
} // namespace Lotte
