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
#include <cctype>
#include <chrono>
#include <cstring>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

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

/** @brief How long a candidate device gets to produce its first callback, in milliseconds. */
constexpr int validationMilliseconds = 200;
/**
 * @brief How long a *named* device gets, in milliseconds.
 *
 * Longer than the automatic probe, and for a reason: the automatic path may try a dozen
 * candidates and would pay this delay for each of them, while a named device is one attempt
 * with no fallback behind it. A JACK or PipeWire server that is still wiring its ports takes
 * longer than a fifth of a second to make its first pull, and the caller asked for *that* sink.
 */
constexpr int namedValidationMilliseconds = 1000;
/** @brief Granularity of the wait above, in milliseconds. */
constexpr int pollMilliseconds = 5;
/** @brief How many devices one construction may try before it gives up. */
constexpr std::size_t maxCandidates = 16;

/**
 * @brief Case-insensitive substring test, for matching a device name from a config file.
 * @param name Device name as PortAudio reports it; may be null.
 * @param needle Text to look for; an empty needle matches nothing.
 */
bool nameContains(const char* name, std::string_view needle) noexcept
{
	if (name == nullptr || needle.empty()) {
		return false;
	}
	const std::size_t nameLength = std::strlen(name);
	if (nameLength < needle.size()) {
		return false;
	}
	auto lower = [](char c) {
		return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	};
	for (std::size_t start = 0; start + needle.size() <= nameLength; ++start) {
		std::size_t offset = 0;
		while (offset < needle.size() && lower(name[start + offset]) == lower(needle[offset])) {
			++offset;
		}
		if (offset == needle.size()) {
			return true;
		}
	}
	return false;
}

/**
 * @brief True when this device *name* is a session mixer's ALSA front end.
 * @param name Device name as PortAudio reports it; may be null.
 *
 * These are the names that reach the pipe a desktop actually listens on: PipeWire and
 * PulseAudio each publish one, `jack` enters a patchbay, and `dmix` at least goes through a
 * software mixer instead of owning the card. They are preferred over `sysdefault` and the
 * `hw:` devices because those two bypass the session mix entirely - which is audible as
 * silence even though the device is perfectly healthy.
 */
bool isSessionMixerPcm(const char* name) noexcept
{
	static constexpr std::string_view mixers[] = { "pipewire", "pulse", "jack", "dmix" };
	if (name == nullptr) {
		return false;
	}
	const std::size_t length = std::strlen(name);
	for (std::string_view mixer : mixers) {
		if (length >= mixer.size()) {
			bool match = true;
			for (std::size_t i = 0; i < mixer.size() && match; ++i) {
				match = std::tolower(static_cast<unsigned char>(name[i])) == mixer[i];
			}
			if (match) {
				return true;
			}
		}
	}
	return false;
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

std::vector<std::string> outputDeviceNames()
{
	std::vector<std::string> names;
#ifdef MH_HAS_PORTAUDIO
	if (!portAudioAvailable()) {
		return names;
	}
	const int count = Pa_GetDeviceCount();
	for (int index = 0; index < count; ++index) {
		const PaDeviceInfo* info = Pa_GetDeviceInfo(PaDeviceIndex(index));
		if (info == nullptr || info->maxOutputChannels < 1) {
			continue;
		}
		const PaHostApiInfo* api = Pa_GetHostApiInfo(info->hostApi);
		std::string line = std::to_string(index);
		line += '\t';
		line += info->name != nullptr ? info->name : "?";
		line += " (";
		line += api != nullptr && api->name != nullptr ? api->name : "?";
		line += ')';
		names.push_back(std::move(line));
	}
#endif
	return names;
}

PortAudioDevice::PortAudioDevice(int sampleRate, uint8_t channels, uint16_t framesPerBuffer,
								 int deviceIndex, std::string_view preferredName)
	: callbackBlocked(false), callbackRunning(false), callbackCount(0), sampleRate(sampleRate),
	  channelCount(channels), framesPerBuffer(framesPerBuffer), paused(true)
{
#ifdef MH_HAS_PORTAUDIO
	const PaError initialized = initializePortAudio();
	if (initialized != paNoError) {
		error = Pa_GetErrorText(initialized);
		return;
	}
	std::vector<PaDeviceIndex> candidates;
	auto consider = [&candidates](PaDeviceIndex index) {
		if (index == paNoDevice) return;
		for (PaDeviceIndex seen : candidates) {
			if (seen == index) return;
		}
		if (candidates.size() < maxCandidates) candidates.push_back(index);
	};
	const int deviceCount = Pa_GetDeviceCount();
	// A named device - by index or by name - is used as asked and never replaced. A caller
	// that names a sink wants that sink or a reason, not a different one.
	bool named = false;
	std::string request;
	if (deviceIndex >= 0) {
		named = true;
		request = "output device " + std::to_string(deviceIndex);
		// An index that names nothing is a different answer from an index that names a silent
		// device, and the caller can only fix the first one by reading the list.
		const PaDeviceInfo* info = Pa_GetDeviceInfo(PaDeviceIndex(deviceIndex));
		if (info == nullptr || info->maxOutputChannels < 1) {
			error = "PortAudio has no " + request
				+ "; outputDeviceNames() lists what there is";
			return;
		}
		consider(PaDeviceIndex(deviceIndex));
	} else if (!preferredName.empty()) {
		named = true;
		request = "output device matching '" + std::string(preferredName) + "'";
		for (int index = 0; index < deviceCount; ++index) {
			const PaDeviceInfo* info = Pa_GetDeviceInfo(PaDeviceIndex(index));
			if (info == nullptr || info->maxOutputChannels < 1) continue;
			if (nameContains(info->name, preferredName)) consider(PaDeviceIndex(index));
		}
	} else {
		// Routed sinks first; see the file block's preference section. The session mixer is
		// what a desktop listens on, and raw hardware reaches it without entering the mix.
		consider(Pa_GetDefaultOutputDevice());
		for (const char* mixer : { "pipewire", "pulse", "jack", "dmix" }) {
			for (int index = 0; index < deviceCount; ++index) {
				const PaDeviceInfo* info = Pa_GetDeviceInfo(PaDeviceIndex(index));
				if (info == nullptr || info->maxOutputChannels < int(channels)) continue;
				if (isSessionMixerPcm(info->name) && nameContains(info->name, mixer)) {
					consider(PaDeviceIndex(index));
				}
			}
		}
		// Each host API's own default - the way into a JACK patchbay.
		const int apiCount = Pa_GetHostApiCount();
		for (int api = 0; api < apiCount; ++api) {
			const PaHostApiInfo* info = Pa_GetHostApiInfo(api);
			if (info != nullptr) consider(info->defaultOutputDevice);
		}
		// Raw hardware, and only now: it works, but it skips the session's processing.
		for (int index = 0; index < deviceCount; ++index) {
			const PaDeviceInfo* info = Pa_GetDeviceInfo(PaDeviceIndex(index));
			if (info == nullptr || info->maxOutputChannels < int(channels)) continue;
			if (info->name != nullptr && std::strncmp(info->name, "sysdefault", 10) == 0) {
				consider(PaDeviceIndex(index));
			}
		}
		for (int index = 0; index < deviceCount; ++index) {
			const PaDeviceInfo* info = Pa_GetDeviceInfo(PaDeviceIndex(index));
			if (info != nullptr && info->maxOutputChannels >= int(channels)) {
				consider(PaDeviceIndex(index));
			}
		}
	}

	PaError lastOpenError = paNoError;
	PaError lastStartError = paNoError;
	for (PaDeviceIndex candidate : candidates) {
		const PaDeviceInfo* info = Pa_GetDeviceInfo(candidate);
		if (info == nullptr) continue;

		PaStreamParameters output {};
		output.device = candidate;
		// paFloat32 interleaved is what the graph produces, so no conversion has to run on
		// the audio thread.
		output.channelCount = channels;
		output.sampleFormat = paFloat32;
		output.suggestedLatency = info->defaultLowOutputLatency > 0.0
			? info->defaultLowOutputLatency : info->defaultHighOutputLatency;
		output.hostApiSpecificStreamInfo = nullptr;

		PaStream* opened = nullptr;
		const PaError result = Pa_OpenStream(&opened, nullptr, &output, double(sampleRate),
							 framesPerBuffer, paNoFlag,
							 &PortAudioDevice::streamCallback, this);
		if (result != paNoError) {
			lastOpenError = result;
			continue;
		}
		// The verification. A stream that opens, starts and reports itself active while never
		// invoking the callback is indistinguishable from a working one from the outside, and
		// it cannot be detected any other way than by counting callbacks.
		callbackCount.store(0);
		const PaError started = Pa_StartStream(opened);
		if (started != paNoError) {
			lastStartError = started;
			Pa_CloseStream(opened);
			continue;
		}
		for (int waited = 0;
			 waited < (named ? namedValidationMilliseconds : validationMilliseconds);
			 waited += pollMilliseconds) {
			if (callbackCount.load() > 0) break;
			std::this_thread::sleep_for(std::chrono::milliseconds(pollMilliseconds));
		}
		const bool delivers = callbackCount.load() > 0;
		// Stop, do not close: the contract is a stream that stays open and paused, ready for
		// `pause(false)` to start it when the graph is wired.
		Pa_StopStream(opened);
		callbackCount.store(0);
		if (!delivers) {
			Pa_CloseStream(opened);
			continue;
		}
		stream = opened;
		chosenDevice = int(candidate);
		const PaHostApiInfo* api = Pa_GetHostApiInfo(info->hostApi);
		deviceLabel = std::string(info->name != nullptr ? info->name : "?") + " ("
			+ (api != nullptr && api->name != nullptr ? api->name : "?") + ")";
		return;
	}
	if (candidates.empty()) {
		error = request.empty()
			? std::string("PortAudio reports no usable output device; outputDeviceNames() lists them")
			: ("no " + request + "; outputDeviceNames() lists what there is");
	} else if (named && lastOpenError != paNoError && lastStartError == paNoError) {
		error = "could not open " + request + ": " + Pa_GetErrorText(lastOpenError);
	} else if (lastStartError != paNoError) {
		error = std::string("could not start the output device: ")
			+ Pa_GetErrorText(lastStartError);
	} else {
		// The failure that motivated all of this: a stream that opens, starts and reports
		// itself active while never calling back. Nothing but the counter can tell.
		error = (named ? request + " did not deliver audio"
					   : std::string("no output device delivered audio"))
			+ ": it opens and starts, but never calls back (a stalled ALSA PCM is the usual "
			  "cause; `pulse`/`pipewire` and the JACK devices are the routable ones)";
	}
#else
	(void)deviceIndex;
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
	// Counted before anything else, because this counter is what tells a caller - and the
	// device-selection probe in the constructor - that this device really is driving the
	// stream. A blocked or empty graph still means the callbacks are arriving.
	callbackCount.fetch_add(1, std::memory_order_relaxed);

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
#ifdef MH_HAS_PORTAUDIO
	PaStream* handle = static_cast<PaStream*>(stream);
	const PaError result = state ? Pa_StopStream(handle) : Pa_StartStream(handle);
	if (result != paNoError) {
		// Recorded rather than swallowed, and `paused` is left describing reality: a device
		// that refuses to start is the difference between "this machine has no sound" and
		// "this build is broken", and only the message says which.
		error = std::string(state ? "Pa_StopStream failed: " : "Pa_StartStream failed: ")
			+ Pa_GetErrorText(result);
		return;
	}
	paused.store(state);
#else
	(void)state;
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
