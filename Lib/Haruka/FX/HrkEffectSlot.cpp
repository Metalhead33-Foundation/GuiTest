#include "HrkEffectSlot.hpp"
#include <Haruka/IO/HrAudioBudget.hpp>

#include <Haruka/Core/HrkAudioError.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

namespace Hrk {

namespace {

/** @brief Clamps a dry/wet mix into the supported range. */
inline float clampWet(float wet) noexcept
{
	if (!std::isfinite(wet)) return 0.0f;
	return std::clamp(wet, 0.0f, 1.0f);
}

/** @brief Splits interleaved frames into per-channel planes. */
void deinterlaceTo(const float* interleaved, float* planar, uintptr_t frames, uintptr_t channels) noexcept
{
	for (uintptr_t c = 0; c < channels; ++c) {
		float* const plane = planar + c * frames;
		for (uintptr_t f = 0; f < frames; ++f) plane[f] = interleaved[f * channels + c];
	}
}

/** @brief Merges per-channel planes into interleaved frames. */
void interlaceTo(const float* planar, float* interleaved, uintptr_t frames, uintptr_t channels) noexcept
{
	for (uintptr_t c = 0; c < channels; ++c) {
		const float* const plane = planar + c * frames;
		for (uintptr_t f = 0; f < frames; ++f) interleaved[f * channels + c] = plane[f];
	}
}

}

EffectSlot::EffectSlot(ChannelCount channelCount, SampleRate sampleRate, FrameCount bufferSize, AudioMemoryBudget* budget)
	: channelCount(channelCount), sampleRate(sampleRate), bufferSize(bufferSize),
	  interleavedBuffer(framesToSamples(bufferSize, channelCount).var, audioMemoryResource(budget)),
	  planarBuffer(framesToSamples(bufferSize, channelCount).var, audioMemoryResource(budget)),
	  scratchBuffer(framesToSamples(bufferSize, channelCount).var, audioMemoryResource(budget)),
	  slots(audioMemoryResource(budget))
{
}

void EffectSlot::refreshInterleavingRequirement()
{
	planarSlotCount = 0;
	for (const SlotEntry& entry : slots) {
		if (entry.effect && entry.effect->requiresDeinterlacing()) ++planarSlotCount;
	}
}

FrameCount EffectSlot::pullSource(FrameCount maxFrames)
{
	FrameCount processed(0);
	FrameCount todo(std::min(maxFrames.var, bufferSize.var));
	while (todo.var) {
		Output out;
		out.dst = &interleavedBuffer[framesToSamples(processed, channelCount).var];
		out.channels = channelCount;
		out.samplerate = sampleRate;
		out.interleaving = InterleavingType::INTERLEAVED;
		out.frameCount = todo;
		const FrameCount produced = playable->outputTo(out);
		const FrameCount accepted(std::min(produced.var, todo.var));
		if (!accepted.var) break;
		processed += accepted.var;
		todo -= accepted.var;
	}
	return processed;
}

FrameCount EffectSlot::outputTo(Output& output)
{
	if (!output.frameCount.var) return FrameCount(0);
	if (output.channels != channelCount) throw ChannelCountMismatchError(output.channels, channelCount);
	if (output.samplerate == SAMPLE_RATE_DONT_CARE) {
		output.samplerate = sampleRate;
	} else if (output.samplerate != sampleRate) {
		throw SamplerateMismatchError(output.samplerate, sampleRate);
	}
	if (!playable) return FrameCount(0);

	const FrameCount frames = pullSource(output.frameCount);
	if (!frames.var) return FrameCount(0);

	const uintptr_t frameCount = uintptr_t(frames.var);
	const uintptr_t channels = uintptr_t(channelCount.var);
	const SampleCount samples = framesToSamples(frames, channelCount);

	// For a single channel the interleaved and planar layouts are byte-identical,
	// so the conversion passes are skipped even when an effect asked for planes.
	const bool planar = planarSlotCount > 0 && channels > 1;

	float* current = interleavedBuffer.data();
	if (planar) {
		deinterlaceTo(current, planarBuffer.data(), frameCount, channels);
		current = planarBuffer.data();
	}

	float* scratch = scratchBuffer.data();
	for (SlotEntry& entry : slots) {
		if (!entry.effect) continue;
		ModificationStream stream;
		stream.src = current;
		stream.dst = scratch;
		stream.frameCount = frames;
		stream.samplerate = sampleRate;
		stream.channels = channelCount;
		stream.interleaving = planar ? InterleavingType::SEPARATE_CHANNELS : InterleavingType::INTERLEAVED;
		entry.effect->process(stream);

		const uintptr_t count = uintptr_t(samples.var);
		if (entry.automaticMakeup) {
			float dryPeak = 0.0f;
			float wetPeak = 0.0f;
			for (uintptr_t i = 0; i < count; ++i) {
				dryPeak = std::max(dryPeak, std::abs(current[i]));
				wetPeak = std::max(wetPeak, std::abs(scratch[i]));
			}
			if (dryPeak > 1e-6f && wetPeak > 1e-6f) {
				const float desired = std::clamp(dryPeak / wetPeak, 0.0625f, 16.0f);
				const float rate = sampleRate.var > 0 ? float(sampleRate.var) : 48000.0f;
				const float alpha = 1.0f - std::exp(-float(frames.var) / (rate * 0.05f));
				entry.automaticMakeupGain += (desired - entry.automaticMakeupGain) * alpha;
				if (!std::isfinite(entry.automaticMakeupGain) || entry.automaticMakeupGain <= 0.0f) {
					entry.automaticMakeupGain = 1.0f;
				}
			}
		}
		const float targetWet = clampWet(entry.wet);
		if (entry.wetRampRemaining == 0) entry.currentWet = targetWet;
		const float makeup = std::isfinite(entry.makeupGain)
			? entry.makeupGain * (entry.automaticMakeup ? entry.automaticMakeupGain : 1.0f) : 1.0f;
		const bool ramping = entry.wetRampRemaining > 0;
		const bool needsBlend = ramping || entry.currentWet < 1.0f || makeup != 1.0f;
		if (needsBlend) {
			if (planar) {
				for (uintptr_t frame = 0; frame < frameCount; ++frame) {
					const float wet = entry.currentWet;
					if (entry.wetRampRemaining > 0) {
						entry.currentWet += entry.wetRampStep;
						if (--entry.wetRampRemaining == 0) entry.currentWet = targetWet;
					}
					const float dryGain = 1.0f - wet;
					const float wetGain = wet * makeup;
					for (uintptr_t channel = 0; channel < channels; ++channel) {
						const uintptr_t index = channel * frameCount + frame;
						scratch[index] = current[index] * dryGain + scratch[index] * wetGain;
					}
				}
			} else {
				for (uintptr_t frame = 0; frame < frameCount; ++frame) {
					const float wet = entry.currentWet;
					if (entry.wetRampRemaining > 0) {
						entry.currentWet += entry.wetRampStep;
						if (--entry.wetRampRemaining == 0) entry.currentWet = targetWet;
					}
					const float dryGain = 1.0f - wet;
					const float wetGain = wet * makeup;
					for (uintptr_t channel = 0; channel < channels; ++channel) {
						const uintptr_t index = frame * channels + channel;
						scratch[index] = current[index] * dryGain + scratch[index] * wetGain;
					}
				}
			}
		}
		std::swap(current, scratch);
	}

	const bool wantsPlanar = output.interleaving == InterleavingType::SEPARATE_CHANNELS && channels > 1;
	if (wantsPlanar) {
		const float* planarData = current;
		if (!planar) {
			// `current` may live in the scratch buffer, so convert into whichever
			// of the two planar-capable buffers is not holding the result.
			float* const target = (current == scratchBuffer.data()) ? planarBuffer.data() : scratchBuffer.data();
			deinterlaceTo(current, target, frameCount, channels);
			planarData = target;
		}
		std::memcpy(output.dst, planarData, samplesToBytes(samples));
	} else {
		const float* interleavedData = current;
		if (planar) {
			interlaceTo(current, interleavedBuffer.data(), frameCount, channels);
			interleavedData = interleavedBuffer.data();
		}
		std::memcpy(output.dst, interleavedData, samplesToBytes(samples));
	}
	return frames;
}

void EffectSlot::addEffect(Effect* effect, float wet, float makeupGain,
	bool automaticMakeup, float wetRampSeconds)
{
	if (!effect) return;
	SlotEntry entry;
	entry.effect = effect;
	entry.wet = clampWet(wet);
	entry.currentWet = entry.wet;
	entry.makeupGain = (std::isfinite(makeupGain) && makeupGain >= 0.0f) ? makeupGain : 1.0f;
	entry.automaticMakeup = automaticMakeup;
	entry.wetRampSeconds = (std::isfinite(wetRampSeconds) && wetRampSeconds > 0.0f)
		? wetRampSeconds : 0.0f;
	slots.push_back(entry);
	if (effect->requiresDeinterlacing()) ++planarSlotCount;
}

bool EffectSlot::removeEffect(const Effect* effect)
{
	const std::size_t index = find(effect);
	if (index == npos) return false;
	slots.erase(slots.begin() + std::ptrdiff_t(index));
	refreshInterleavingRequirement();
	return true;
}

std::size_t EffectSlot::removeEffects(const Effect* effect)
{
	const std::size_t before = slots.size();
	slots.erase(std::remove_if(slots.begin(), slots.end(), [effect](const SlotEntry& entry) {
		return entry.effect == effect;
	}), slots.end());
	const std::size_t removed = before - slots.size();
	if (removed) refreshInterleavingRequirement();
	return removed;
}

void EffectSlot::clearEffects()
{
	slots.clear();
	planarSlotCount = 0;
}

bool EffectSlot::setWet(std::size_t index, float wet)
{
	if (index >= slots.size()) return false;
	SlotEntry& entry = slots[index];
	const float target = clampWet(wet);
	entry.wet = target;
	const float seconds = (std::isfinite(entry.wetRampSeconds) && entry.wetRampSeconds > 0.0f)
		? entry.wetRampSeconds : 0.0f;
	if (seconds > 0.0f && sampleRate.var > 0) {
		const std::size_t rampFrames = std::max<std::size_t>(1,
			std::size_t(std::llround(double(seconds) * double(sampleRate.var))));
		if (rampFrames > 1) {
			entry.wetRampRemaining = rampFrames;
			entry.wetRampStep = (target - entry.currentWet) / float(rampFrames);
			return true;
		}
	}
	entry.currentWet = target;
	entry.wetRampRemaining = 0;
	entry.wetRampStep = 0.0f;
	return true;
}

bool EffectSlot::setWet(std::size_t index, float wet, float rampSeconds)
{
	if (index >= slots.size()) return false;
	slots[index].wetRampSeconds = (std::isfinite(rampSeconds) && rampSeconds > 0.0f)
		? rampSeconds : 0.0f;
	return setWet(index, wet);
}

bool EffectSlot::setWetRampTime(std::size_t index, float seconds)
{
	if (index >= slots.size()) return false;
	slots[index].wetRampSeconds = (std::isfinite(seconds) && seconds > 0.0f) ? seconds : 0.0f;
	return true;
}

bool EffectSlot::setMakeupGain(std::size_t index, float gain)
{
	if (index >= slots.size()) return false;
	if (!std::isfinite(gain) || gain < 0.0f) return false;
	slots[index].makeupGain = gain;
	return true;
}

bool EffectSlot::setAutomaticMakeup(std::size_t index, bool enabled)
{
	if (index >= slots.size()) return false;
	if (slots[index].automaticMakeup != enabled) {
		slots[index].automaticMakeup = enabled;
		slots[index].automaticMakeupGain = 1.0f;
	}
	return true;
}

std::size_t EffectSlot::find(const Effect* effect) const
{
	for (std::size_t i = 0; i < slots.size(); ++i) {
		if (slots[i].effect == effect) return i;
	}
	return npos;
}

}

