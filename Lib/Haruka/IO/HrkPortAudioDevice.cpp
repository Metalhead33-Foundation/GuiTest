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
#include <Elvavena/Util/Core/ElvStringUtil.hpp>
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
/** @brief How many devices one construction/reconnect may try before it gives up. */
constexpr std::size_t maxCandidates = 16;
/** @brief Supervisor wake-up interval in milliseconds. */
constexpr int supervisorPollMilliseconds = 100;
/** @brief Minimum delay between failed reconnect attempts in milliseconds. */
constexpr int reconnectBackoffMilliseconds = 1000;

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
	for (std::size_t start = 0; start + needle.size() <= nameLength; ++start) {
		std::size_t offset = 0;
		while (offset < needle.size() && Elv::Util::asciiLowerChar(name[start + offset])
				== Elv::Util::asciiLowerChar(needle[offset])) {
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
				match = Elv::Util::asciiLowerChar(name[i]) == mixer[i];
			}
			if (match) {
				return true;
			}
		}
	}
	return false;
}

/** @brief Appends a device index once, bounded by @ref maxCandidates. */
void addCandidate(std::vector<PaDeviceIndex>& candidates, PaDeviceIndex index)
{
	if (index == paNoDevice) return;
	for (PaDeviceIndex seen : candidates) {
		if (seen == index) return;
	}
	if (candidates.size() < maxCandidates) candidates.push_back(index);
}

/**
 * @brief Builds the ordered candidate list for the configured selection policy.
 * @param requestedDeviceIndex Explicit index, or -1 when the caller did not name one.
 * @param preferredName Name substring, or empty when the caller did not name one.
 * @param channels Required output channel count.
 * @param excluded Device to skip first (the lost sink) in automatic selection; it is
 *        appended as a last fallback so a recovered device can still be used.
 * @return Candidate device indices, preferring routed session sinks.
 */
std::vector<PaDeviceIndex> buildCandidates(int requestedDeviceIndex,
	std::string_view preferredName, uint8_t channels, PaDeviceIndex excluded)
{
	std::vector<PaDeviceIndex> candidates;
	const int deviceCount = Pa_GetDeviceCount();
	if (deviceCount < 0) return candidates;
	if (requestedDeviceIndex >= 0) {
		const PaDeviceInfo* info = Pa_GetDeviceInfo(PaDeviceIndex(requestedDeviceIndex));
		if (info != nullptr && info->maxOutputChannels >= 1) {
			addCandidate(candidates, PaDeviceIndex(requestedDeviceIndex));
		}
		return candidates;
	}
	if (!preferredName.empty()) {
		for (int index = 0; index < deviceCount; ++index) {
			const PaDeviceInfo* info = Pa_GetDeviceInfo(PaDeviceIndex(index));
			if (info == nullptr || info->maxOutputChannels < 1) continue;
			if (nameContains(info->name, preferredName)) addCandidate(candidates, PaDeviceIndex(index));
		}
		return candidates;
	}
	auto addAutomatic = [&candidates, excluded](PaDeviceIndex index) {
		if (index == excluded) return;
		addCandidate(candidates, index);
	};
	addAutomatic(Pa_GetDefaultOutputDevice());
	for (const char* mixer : { "pipewire", "pulse", "jack", "dmix" }) {
		for (int index = 0; index < deviceCount; ++index) {
			const PaDeviceInfo* info = Pa_GetDeviceInfo(PaDeviceIndex(index));
			if (info == nullptr || info->maxOutputChannels < int(channels)) continue;
			if (isSessionMixerPcm(info->name) && nameContains(info->name, mixer)) {
				addAutomatic(PaDeviceIndex(index));
			}
		}
	}
	const int apiCount = Pa_GetHostApiCount();
	for (int api = 0; api < apiCount; ++api) {
		const PaHostApiInfo* info = Pa_GetHostApiInfo(api);
		if (info != nullptr) addAutomatic(info->defaultOutputDevice);
	}
	for (int index = 0; index < deviceCount; ++index) {
		const PaDeviceInfo* info = Pa_GetDeviceInfo(PaDeviceIndex(index));
		if (info == nullptr || info->maxOutputChannels < int(channels)) continue;
		if (info->name != nullptr && std::strncmp(info->name, "sysdefault", 10) == 0) {
			addAutomatic(PaDeviceIndex(index));
		}
	}
	for (int index = 0; index < deviceCount; ++index) {
		const PaDeviceInfo* info = Pa_GetDeviceInfo(PaDeviceIndex(index));
		if (info != nullptr && info->maxOutputChannels >= int(channels)) {
			addAutomatic(PaDeviceIndex(index));
		}
	}
	if (excluded != paNoDevice) addCandidate(candidates, excluded);
	return candidates;
}
#endif

} // namespace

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


PortAudioDevice::PortAudioDevice(int rate, uint8_t channels, uint16_t frames,
	int deviceIndex, std::string_view preferredName)
	: callbackBlocked(false), callbackRunning(false), callbackCount(0), sampleRate(rate),
	  channelCount(channels), framesPerBuffer(frames), paused(true)
{
	requestedDeviceIndex = deviceIndex;
	preferredDeviceName.assign(preferredName.begin(), preferredName.end());
#ifdef MH_HAS_PORTAUDIO
	try {
		if (openReplacementLocked(false, true) && stream.load() != nullptr) {
			ensureSupervisorStarted();
		}
	} catch (...) {
		// Allocation failure during start-up leaves the device unusable but explained.
		closeStreamLocked();
		error = "PortAudio device start-up ran out of memory";
		chosenDevice.store(-1);
		paused.store(true);
	}
#else
	(void)deviceIndex;
	(void)preferredName;
	error = "Haruka was built without PortAudio (pkg-config found no portaudio-2.0)";
#endif
}

PortAudioDevice::~PortAudioDevice()
{
	supervisorStop.store(true);
	if (supervisorThread.joinable()) supervisorThread.join();
	std::lock_guard<std::mutex> lock(controlMutex);
	desiredRunning.store(false);
	closeStreamLocked();
}

void PortAudioDevice::closeStreamLocked() noexcept
{
#ifdef MH_HAS_PORTAUDIO
	void* const raw = stream.exchange(nullptr);
	if (raw != nullptr) {
		PaStream* const handle = static_cast<PaStream*>(raw);
		if (!paused.load()) {
			Pa_StopStream(handle);
		}
		Pa_CloseStream(handle);
	}
#else
	stream.store(nullptr);
#endif
	paused.store(true);
}


bool PortAudioDevice::openReplacementLocked(bool startAfterOpen, bool initial)
{
#ifdef MH_HAS_PORTAUDIO
	const PaError initialized = initializePortAudio();
	if (initialized != paNoError) {
		error = Pa_GetErrorText(initialized);
		paused.store(true);
		return false;
	}
	const bool named = requestedDeviceIndex >= 0 || !preferredDeviceName.empty();
	std::string request;
	if (requestedDeviceIndex >= 0) {
		request = "output device " + std::to_string(requestedDeviceIndex);
	} else if (!preferredDeviceName.empty()) {
		request = "output device matching '" + preferredDeviceName + "'";
	}
	const int previousIndex = chosenDevice.load();
	const PaDeviceIndex excluded = previousIndex >= 0 ? PaDeviceIndex(previousIndex) : paNoDevice;
	const std::vector<PaDeviceIndex> candidates = buildCandidates(requestedDeviceIndex,
		preferredDeviceName, channelCount, excluded);
	if (candidates.empty()) {
		if (requestedDeviceIndex >= 0) {
			error = "PortAudio has no output device " + std::to_string(requestedDeviceIndex)
				+ "; outputDeviceNames() lists what there is";
		} else if (!preferredDeviceName.empty()) {
			error = "no " + request + "; outputDeviceNames() lists what there is";
		} else {
			error = "PortAudio reports no usable output device; outputDeviceNames() lists them";
		}
		paused.store(true);
		return false;
	}
	PaError lastOpenError = paNoError;
	PaError lastStartError = paNoError;
	for (PaDeviceIndex candidate : candidates) {
		const PaDeviceInfo* info = Pa_GetDeviceInfo(candidate);
		if (info == nullptr || info->maxOutputChannels < 1) continue;
		PaStreamParameters output {};
		output.device = candidate;
		// paFloat32 interleaved is what the graph produces, so no conversion has to run on
		// the audio thread.
		output.channelCount = channelCount;
		output.sampleFormat = paFloat32;
		output.suggestedLatency = info->defaultLowOutputLatency > 0.0
			? info->defaultLowOutputLatency : info->defaultHighOutputLatency;
		output.hostApiSpecificStreamInfo = nullptr;
		PaStream* opened = nullptr;
		const PaError result = Pa_OpenStream(&opened, nullptr, &output, double(sampleRate),
			framesPerBuffer, paNoFlag, &PortAudioDevice::streamCallback, this);
		if (result != paNoError) {
			lastOpenError = result;
			continue;
		}
		if (initial) callbackCount.store(0);
		const unsigned long before = callbackCount.load();
		probing.store(true);
		const PaError started = Pa_StartStream(opened);
		if (started != paNoError) {
			probing.store(false);
			lastStartError = started;
			Pa_CloseStream(opened);
			continue;
		}
		for (int waited = 0;
			 waited < (named ? namedValidationMilliseconds : validationMilliseconds);
			 waited += pollMilliseconds) {
			if (callbackCount.load() > before) break;
			std::this_thread::sleep_for(std::chrono::milliseconds(pollMilliseconds));
		}
		const bool delivers = callbackCount.load() > before;
		Pa_StopStream(opened);
		probing.store(false);
		if (!delivers) {
			Pa_CloseStream(opened);
			continue;
		}
		if (startAfterOpen) {
			const PaError restarted = Pa_StartStream(opened);
			if (restarted != paNoError) {
				lastStartError = restarted;
				Pa_CloseStream(opened);
				continue;
			}
		}
		stream.store(opened);
		chosenDevice.store(int(candidate));
		const PaHostApiInfo* api = Pa_GetHostApiInfo(info->hostApi);
		deviceLabel = std::string(info->name != nullptr ? info->name : "?") + " ("
			+ (api != nullptr && api->name != nullptr ? api->name : "?") + ")";
		error.clear();
		paused.store(!startAfterOpen);
		if (initial) callbackCount.store(0);
		return true;
	}
	if (named && lastOpenError != paNoError && lastStartError == paNoError) {
		error = "could not open " + request + ": " + Pa_GetErrorText(lastOpenError);
	} else if (lastStartError != paNoError) {
		error = std::string("could not start the output device: ")
			+ Pa_GetErrorText(lastStartError);
	} else {
		error = (named ? request + " did not deliver audio"
				   : std::string("no output device delivered audio"))
			+ ": it opens and starts, but never calls back (a stalled ALSA PCM is the usual "
			  "cause; `pulse`/`pipewire` and the JACK devices are the routable ones)";
	}
	paused.store(true);
	return false;
#else
	(void)startAfterOpen;
	(void)initial;
	error = "Haruka was built without PortAudio (pkg-config found no portaudio-2.0)";
	paused.store(true);
	return false;
#endif
}

bool PortAudioDevice::reconnectLocked(bool startAfterOpen)
{
	closeStreamLocked();
	const bool ok = openReplacementLocked(startAfterOpen, false);
	if (ok) reconnectCount.fetch_add(1);
	return ok;
}


void PortAudioDevice::ensureSupervisorStarted() noexcept
{
	if (supervisorThread.joinable() || stream.load() == nullptr || supervisorStop.load()) return;
	try {
		supervisorThread = std::thread([this]() { supervisorLoop(); });
	} catch (...) {
		// A host that cannot create the watchdog thread keeps the device itself usable.
	}
}

void PortAudioDevice::supervisorLoop() noexcept
{
#ifdef MH_HAS_PORTAUDIO
	using Clock = std::chrono::steady_clock;
	auto lastProgress = Clock::now();
	auto lastAttempt = Clock::now();
	unsigned long lastCount = callbackCount.load();
	while (!supervisorStop.load()) {
		std::this_thread::sleep_for(std::chrono::milliseconds(supervisorPollMilliseconds));
		if (supervisorStop.load()) break;
		if (!desiredRunning.load()) {
			lastProgress = Clock::now();
			lastCount = callbackCount.load();
			continue;
		}
		std::lock_guard<std::mutex> lock(controlMutex);
		if (supervisorStop.load()) break;
		const auto now = Clock::now();
		const unsigned long count = callbackCount.load();
		if (count != lastCount) {
			lastCount = count;
			lastProgress = now;
		}
		void* const raw = stream.load();
		if (raw == nullptr) {
			if (!autoReconnectEnabled.load()) {
				desiredRunning.store(false);
				paused.store(true);
				continue;
			}
			const auto sinceAttempt = std::chrono::duration_cast<std::chrono::milliseconds>(
				now - lastAttempt).count();
			if (sinceAttempt < reconnectBackoffMilliseconds) continue;
			lastAttempt = now;
			try {
				if (reconnectLocked(true)) {
					lastCount = callbackCount.load();
					lastProgress = Clock::now();
				}
			} catch (...) {
				error = "PortAudio reconnect ran out of memory";
			}
			continue;
		}
		const PaError active = Pa_IsStreamActive(static_cast<PaStream*>(raw));
		const auto stalled = std::chrono::duration_cast<std::chrono::milliseconds>(
			now - lastProgress).count();
		const long long threshold = static_cast<long long>(stallTimeoutMs.load());
		if (active == 1 && stalled < threshold) continue;
		if (!autoReconnectEnabled.load()) continue;
		const auto sinceAttempt = std::chrono::duration_cast<std::chrono::milliseconds>(
			now - lastAttempt).count();
		if (sinceAttempt < reconnectBackoffMilliseconds) continue;
		lastAttempt = now;
		try {
			if (reconnectLocked(true)) {
				lastCount = callbackCount.load();
				lastProgress = Clock::now();
			}
		} catch (...) {
			error = "PortAudio reconnect ran out of memory";
		}
	}
#else
	(void)supervisorStop;
#endif
}

void PortAudioDevice::pause(bool state)
{
	if (state) {
		std::lock_guard<std::mutex> lock(controlMutex);
		desiredRunning.store(false);
		if (stream.load() == nullptr) {
			paused.store(true);
			return;
		}
		if (paused.load()) return;
#ifdef MH_HAS_PORTAUDIO
		const PaError result = Pa_StopStream(static_cast<PaStream*>(stream.load()));
		if (result != paNoError) {
			error = std::string("Pa_StopStream failed: ") + Pa_GetErrorText(result);
			return;
		}
#endif
		paused.store(true);
		return;
	}
	std::lock_guard<std::mutex> lock(controlMutex);
	if (stream.load() == nullptr) {
		if (chosenDevice.load() < 0) return;
		desiredRunning.store(true);
		if (reconnectLocked(true)) ensureSupervisorStarted();
		return;
	}
	desiredRunning.store(true);
	if (!paused.load()) return;
#ifdef MH_HAS_PORTAUDIO
	const PaError result = Pa_StartStream(static_cast<PaStream*>(stream.load()));
	if (result != paNoError) {
		error = std::string("Pa_StartStream failed: ") + Pa_GetErrorText(result);
		if (autoReconnectEnabled.load()) reconnectLocked(true);
		return;
	}
#endif
	paused.store(false);
}

void PortAudioDevice::setAutoReconnect(bool enabled) noexcept
{
	autoReconnectEnabled.store(enabled);
}

void PortAudioDevice::setStallTimeoutMilliseconds(unsigned int milliseconds) noexcept
{
	stallTimeoutMs.store(std::max(50u, milliseconds));
}

bool PortAudioDevice::reconnect()
{
	std::lock_guard<std::mutex> lock(controlMutex);
	const bool shouldRun = desiredRunning.load() || !paused.load();
	const bool ok = reconnectLocked(shouldRun);
	if (ok) ensureSupervisorStarted();
	return ok;
}


int PortAudioDevice::streamCallback(const void* input, void* output, unsigned long frameCount,
	const ::PaStreamCallbackTimeInfo* timeInfo, unsigned long statusFlags, void* userData)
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
	// buffer and not uninitialised memory. This is also what a locked or probing device
	// hands the hardware, so every early return below is already correct.
	std::memset(destination, 0, frames * uintptr_t(channelCount) * sizeof(float));

	// The gate. `lock()` sets `callbackBlocked` and then waits for `callbackRunning`, and
	// both sides use sequentially consistent ordering, which orders the store-load pairs:
	// either the callback sees the block and backs out before touching the graph, or
	// `lock()` sees the callback running and waits for it to finish. No mutex is involved,
	// so the audio thread never inherits a delay from the thread that holds the lock. The
	// reconnect probe uses the same gate through `probing` so a candidate replacement cannot
	// briefly pull the live graph while it is being verified.
	if (callbackBlocked.load() || probing.load()) {
		return;
	}
	callbackRunning.store(true);
	if (callbackBlocked.load() || probing.load()) {
		callbackRunning.store(false);
		return;
	}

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
				// caller hears a dropout instead of the process dying.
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

} // namespace Hrk
