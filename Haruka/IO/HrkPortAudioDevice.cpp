/**
 * @file HrkPortAudioDevice.cpp
 * @brief PortAudio output stream for Haruka, and its unavailable-build stub.
 *
 * PortAudio's header is included here and nowhere else: `HrkPortAudioDevice.hpp` forward
 * declares the one struct its callback signature names, so a host that links Haruka does
 * not gain PortAudio's include path, and a build without the library compiles this file
 * down to a device that reports why it cannot work.
 */
#include "HrkPortAudioDevice.hpp"
#include <algorithm>
#include <cstring>
#include <thread>
#include <utility>

#ifdef MH_HAS_PORTAUDIO
#include <portaudio.h>
#endif

namespace {

#ifdef MH_HAS_PORTAUDIO
/**
 * @brief Runs the process-wide `Pa_Initialize()` on first use.
 *
 * Haruka never calls `Pa_Terminate()`: a device is expected to live as long as the
 * process, and terminating a host API underneath a running stream is a use-after-free
 * dressed up as cleanup. One initialization also means two devices cannot race each
 * other into a half-initialized PortAudio.
 */
PaError initializePortAudio() noexcept
{
	static const PaError result = Pa_Initialize();
	return result;
}
#endif

}

namespace Hrk {

bool portAudioAvailable() noexcept
{
#ifdef MH_HAS_PORTAUDIO
	return initializePortAudio() == paNoError;
#else
	return false;
#endif
}

PortAudioDevice::PortAudioDevice(int sampleRate, uint8_t channels, uint16_t framesPerBuffer)
	: callbackBlocked(false), callbackRunning(false), sampleRate(sampleRate),
	  channelCount(channels), framesPerBuffer(framesPerBuffer), paused(true)
{
#ifdef MH_HAS_PORTAUDIO
	const PaError initialized = initializePortAudio();
	if (initialized != paNoError) {
		error = Pa_GetErrorText(initialized);
		return;
	}
	const PaDeviceIndex outputDevice = Pa_GetDefaultOutputDevice();
	if (outputDevice == paNoDevice) {
		error = "PortAudio reports no default output device";
		return;
	}
	const PaDeviceInfo* deviceInfo = Pa_GetDeviceInfo(outputDevice);
	if (deviceInfo == nullptr) {
		error = "PortAudio has no information for the default output device";
		return;
	}

	PaStreamParameters output {};
	output.device = outputDevice;
	// paFloat32 interleaved is what the graph produces, so no conversion has to run on
	// the audio thread.
	output.channelCount = channels;
	output.sampleFormat = paFloat32;
	output.suggestedLatency = deviceInfo->defaultLowOutputLatency;
	output.hostApiSpecificStreamInfo = nullptr;

	PaStream* opened = nullptr;
	const PaError result = Pa_OpenStream(&opened, nullptr, &output, double(sampleRate),
					     framesPerBuffer, paNoFlag,
					     &PortAudioDevice::streamCallback, this);
	if (result != paNoError) {
		error = Pa_GetErrorText(result);
		return;
	}
	stream = opened;
#else
	error = "Haruka was built without PortAudio (pkg-config found no portaudio-2.0)";
#endif
}

PortAudioDevice::~PortAudioDevice()
{
#ifdef MH_HAS_PORTAUDIO
	if (stream == nullptr) {
		return;
	}
	PaStream* handle = static_cast<PaStream*>(stream);
	// Stop first: closing an active stream also stops it, but only after asking, and a
	// caller that finds a silent device much later is harder to debug than one that is
	// stopped here, deterministically.
	if (!paused.load()) {
		Pa_StopStream(handle);
	}
	Pa_CloseStream(handle);
	stream = nullptr;
#endif
}

int PortAudioDevice::streamCallback(const void* input, void* output, unsigned long frameCount,
				    const ::PaStreamCallbackTimeInfo* timeInfo,
				    unsigned long statusFlags, void* userData)
{
	(void)input;
	(void)timeInfo;
	(void)statusFlags;
#ifdef MH_HAS_PORTAUDIO
	if (auto* device = static_cast<PortAudioDevice*>(userData); device != nullptr && output != nullptr) {
		device->pull(static_cast<float*>(output), uintptr_t(frameCount));
	}
	// Keep running until the caller stops or closes the stream; the graph running dry is
	// silence, not the end of the stream.
	return paContinue;
#else
	// Unreachable: a build without PortAudio never opens a stream, so nothing can call
	// this. It still has to return the value PortAudio expects from a continuing callback.
	(void)output;
	(void)userData;
	(void)frameCount;
	return 0; // paContinue
#endif
}

void PortAudioDevice::pull(float* destination, uintptr_t frames) noexcept
{
	// Silence first: whatever the graph does not fill has to be silence, not the previous
	// buffer and not uninitialised memory. This is also what a locked device hands the
	// hardware, so both early returns below are already correct.
	std::memset(destination, 0, frames * uintptr_t(channelCount) * sizeof(float));

	// The gate. `lock()` sets `callbackBlocked` and then waits for `callbackRunning`, and
	// both sides use sequentially consistent ordering, which orders the store-load pairs:
	// either the callback sees the block and backs out before touching the graph, or
	// `lock()` sees the callback running and waits for it to finish. No mutex is involved,
	// so the audio thread never inherits a delay from the thread that holds the lock.
	if (callbackBlocked.load()) {
		return;
	}
	callbackRunning.store(true);
	if (callbackBlocked.load()) {
		callbackRunning.store(false);
		return;
	}

	// The graph cannot change under this copy: a mutator has to hold the lock, and the lock
	// is only released once `callbackRunning` is back to false.
	const sPlayable source = playable;
	if (source) {
		float* cursor = destination;
		uintptr_t remaining = frames;
		while (remaining != 0) {
			Output out;
			out.dst = cursor;
			out.samplerate = SampleRate(sampleRate);
			out.channels = ChannelCount(channelCount);
			out.frameCount = FrameCount(remaining);
			out.interleaving = InterleavingType::INTERLEAVED;
			FrameCount produced;
			try {
				produced = source->outputTo(out);
			} catch (...) {
				// A node that throws here - `SoundSource::outputTo()` does on a format
				// mismatch - would otherwise unwind straight into PortAudio's C frame,
				// which is undefined behaviour. The rest of this buffer stays silent; the
				// caller hears a dropout instead of the process dying. Haruka's contract
				// already says formats must match before the graph reaches a device.
				break;
			}
			if (produced.var == 0) {
				break;
			}
			const uintptr_t done = std::min<uintptr_t>(uintptr_t(produced.var), remaining);
			cursor += done * uintptr_t(channelCount);
			remaining -= done;
		}
	}

	callbackRunning.store(false);
}

void PortAudioDevice::lock()
{
	callbackBlocked.store(true);
	// A callback already inside `pull()` has to finish before the graph may be touched. It
	// never waits for anything, so this loop always terminates.
	while (callbackRunning.load()) {
		std::this_thread::yield();
	}
}

void PortAudioDevice::unlock()
{
	callbackBlocked.store(false);
}

void PortAudioDevice::pause(bool state)
{
	if (stream == nullptr || paused.load() == state) {
		return;
	}
	paused.store(state);
#ifdef MH_HAS_PORTAUDIO
	PaStream* handle = static_cast<PaStream*>(stream);
	if (state) {
		Pa_StopStream(handle);
	} else {
		Pa_StartStream(handle);
	}
#endif
}

sPlayable PortAudioDevice::getPlayable() const
{
	return playable;
}

void PortAudioDevice::setPlayable(const sPlayable& value)
{
	playable = value;
}

void PortAudioDevice::setPlayable(sPlayable&& value)
{
	playable = std::move(value);
}

}
