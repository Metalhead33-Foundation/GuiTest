#include "HrkSpatialRenderer.hpp"
#include <Haruka/IO/HrAudioBudget.hpp>

#include <Haruka/Core/HrkAudioError.hpp>
#include <algorithm>
#include <cstring>

namespace Hrk {

SpatialRenderRequest makeSpatialRenderRequest(const AudioScene& scene, std::uint64_t serial)
{
	SpatialRenderRequest request;
	request.listener = scene.listener();
	for (const ActorVoice& voice : scene.voices()) {
		if (voice.serial != serial) continue;
		request.source.actor = voice.actor;
		request.source.sound = voice.sound;
		request.source.position = scene.sourcePositionOf(serial);
		request.source.velocity = voice.velocity;
		request.source.direction = voice.parameters.direction;
		request.source.gain = scene.gainOf(serial);
		request.source.pitch = voice.parameters.pitch;
		request.source.dopplerPitch = scene.dopplerPitchOf(serial);
		return request;
	}
	request.source.gain = 0.0f;
	return request;
}

BinauralPanner::BinauralPanner(ChannelCount channels, SampleRate rate, FrameCount frames,
	AudioMemoryBudget* budget)
	: inputChannels(channels), sampleRate(rate), bufferSize(frames),
	  inputBuffer(framesToSamples(frames, channels).var, audioMemoryResource(budget)),
	  leftBuffer(uintptr_t(frames.var), 0.0f, audioMemoryResource(budget)),
	  rightBuffer(uintptr_t(frames.var), 0.0f, audioMemoryResource(budget))
{
}

bool BinauralPanner::setRenderer(BinauralRenderer* newRenderer)
{
	renderer = newRenderer;
	if (renderer == nullptr) {
		rendererReady = false;
		return true;
	}
	rendererReady = renderer->configure(sampleRate, inputChannels, bufferSize);
	return rendererReady;
}

FrameCount BinauralPanner::outputTo(Output& output)
{
	if (!output.frameCount.var) return FrameCount(0);
	if (output.channels != ChannelCount(2)) {
		throw ChannelCountMismatchError(output.channels, ChannelCount(2));
	}
	if (output.samplerate == SAMPLE_RATE_DONT_CARE) {
		output.samplerate = sampleRate;
	} else if (output.samplerate != sampleRate) {
		throw SamplerateMismatchError(output.samplerate, sampleRate);
	}
	if (!playable || renderer == nullptr || !rendererReady || !bufferSize.var) return FrameCount(0);
	const FrameCount requested(std::min(output.frameCount.var, bufferSize.var));
	if (!requested.var) return FrameCount(0);

	FrameCount processed(0);
	FrameCount todo(requested);
	while (todo.var) {
		Output packet;
		packet.dst = inputBuffer.data() + framesToSamples(processed, inputChannels).var;
		packet.frameCount = todo;
		packet.samplerate = sampleRate;
		packet.channels = inputChannels;
		packet.interleaving = InterleavingType::INTERLEAVED;
		const FrameCount produced = playable->outputTo(packet);
		const FrameCount accepted(std::min(produced.var, todo.var));
		if (!accepted.var) break;
		processed += accepted.var;
		todo -= accepted.var;
	}
	if (!processed.var) return FrameCount(0);

	const FrameCount rendered = renderer->render(request, inputBuffer.data(),
		leftBuffer.data(), rightBuffer.data(), processed);
	const FrameCount produced(std::min(rendered.var, processed.var));
	if (!produced.var) return FrameCount(0);
	const uintptr_t count = uintptr_t(produced.var);
	if (output.interleaving == InterleavingType::SEPARATE_CHANNELS) {
		std::memcpy(output.dst, leftBuffer.data(), count * sizeof(float));
		std::memcpy(output.dst + count, rightBuffer.data(), count * sizeof(float));
	} else {
		for (uintptr_t frame = 0; frame < count; ++frame) {
			output.dst[frame * 2] = leftBuffer[frame];
			output.dst[frame * 2 + 1] = rightBuffer[frame];
		}
	}
	return produced;
}

void BinauralPanner::reset()
{
	if (renderer != nullptr && rendererReady) renderer->reset();
}

} // namespace Hrk
