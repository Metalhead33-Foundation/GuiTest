#ifndef HRKPORTAUDIODEVICE_HPP
#define HRKPORTAUDIODEVICE_HPP
/**
 * @file HrkPortAudioDevice.hpp
 * @brief PortAudio output device for a pull-based Haruka graph.
 *
 * Haruka is a graph, not an audio server: `Playable::outputTo(Output&)` produces frames
 * when something *asks* for them, and nothing in the graph owns a thread. This class is
 * the thing that asks. It opens one PortAudio output stream, and PortAudio calls back
 * into the graph from its own realtime thread, filling the device buffer.
 *
 * @section hrk_portaudio_build Optional dependency
 *
 * PortAudio is optional, exactly like Euphemy's io_uring wrapper: `Haruka.pro` enables it
 * when `pkg-config --exists portaudio-2.0` succeeds and defines `MH_HAS_PORTAUDIO`.
 * Without it the class still exists and still links, `portAudioAvailable()` answers
 * @c false, and every construction leaves `isValid()` false with an explanatory
 * `errorMessage()` - so a host that has no audio hardware, or a build without the
 * library, needs no conditional compilation of its own.
 *
 * @section hrk_portaudio_locking Locking, and what "the callback is not running" means
 *
 * The class is the *only* synchronisation point between the audio thread and the caller.
 * `lock()` waits until the callback is not running and keeps it from starting again, and
 * `unlock()` releases it - the same guarantee a windowing library's device lock gives.
 *
 * It is implemented with two atomics rather than a mutex, and that is a deliberate
 * difference: a callback that blocked on a mutex would inherit whatever delay the locking
 * thread is under, and stopping a PortAudio stream *waits for the in-flight callback*, so a
 * caller that paused while holding a mutex-based lock would deadlock against its own
 * callback. Here the callback never blocks: while the lock is held it sees the block flag,
 * fills silence and returns, so both the lock and `pause()` make progress.
 *
 * Rules that follow, and that a caller cannot ignore:
 *
 * - every mutator of the graph a device feeds - `setPlayable`, a `Mixer`'s child map, a
 *   `SoundPlayer::play()` - must be called with the device locked. Haruka's nodes are
 *   plain containers; they do not lock anything themselves;
 * - `lock()`/`unlock()` are not recursive and must be called from the same thread, so a
 *   scoped guard is the intended spelling;
 * - a lock held for a long time is heard as silence, not as a stall: the callback keeps
 *   feeding the device, it just has nothing to say. The critical section is still meant to
 *   be a pointer swap, not a decode.
 *
 * @note A stream is opened **paused**, mirroring what a callback-driven API forces on a
 *       caller: wire the graph first, then `pause(false)`. Starting it earlier would run
 *       the callback over a half-built graph.
 *
 * @section hrk_portaudio_selection Which device, and why the default is not trusted
 *
 * `Pa_GetDefaultOutputDevice()` is a *name*, not a guarantee. On a host whose ALSA `default`
 * PCM is a plugin graph (a `plug` over a daemon that is not running, a stalled `dmix`, a
 * `null` slave), PortAudio opens it successfully, `Pa_StartStream` returns @c paNoError, the
 * stream reports itself active - and the callback is never invoked. The application is then
 * silent with nothing to log, which is exactly the bug this section exists to prevent.
 *
 * The constructor therefore *verifies* the device: it opens a stream, starts it, waits up to
 * a fifth of a second for the first callback, and stops it again. The first candidate that
 * proves itself is kept (still paused, as the contract above says).
 *
 * @section hrk_portaudio_preference Preferring the system mixer over raw hardware
 *
 * Passing the callback test is necessary and **not sufficient**: `sysdefault` and the `hw:`
 * devices pass it and are still the wrong answer on a desktop. They reach the card directly,
 * so the audio never enters the session's mixer - PipeWire, PulseAudio, a JACK graph - and a
 * user whose output is routed through one of those hears nothing while every counter says the
 * device is healthy. That is the second half of the same bug this section exists for.
 *
 * The candidate order is therefore *routed sinks first*: the system default, then the PCMs a
 * session mixer publishes (`pipewire`, `pulse`), then each host API's own default device (which
 * is how a JACK patchbay is reached), then `sysdefault`, and only then the individual devices.
 * A caller that knows better names one: `PortAudioDevice`'s `deviceIndex` or its
 * `preferredName` (a case-insensitive substring of the device name, e.g. `"Easy Effects Sink"`
 * or `"pulse"`), and `outputDeviceNames()` lists what there is to choose from.
 *
 * @section hrk_portaudio_reconnect Runtime device loss
 *
 * A stream can disappear after it was accepted: a USB sink is unplugged, a PipeWire/Pulse
 * daemon restarts, or a driver simply stops calling back. PortAudio reports no callback for
 * that, so a supervisor thread watches `Pa_IsStreamActive` and callback progress while the
 * stream is meant to be running. A stopped stream, or one whose callback count has not
 * advanced for `stallTimeoutMilliseconds` (default 1500 ms), is treated as lost.
 *
 * The supervisor closes the lost stream, rebuilds the same candidate policy without the
 * lost sink first (auto selection may move to the next candidate; a named index prefers the
 * same index and a preferred name re-resolves the matching names), verifies the replacement
 * by waiting for a real callback, and resumes it if the device was running. `reconnects()`
 * counts successful replacements. If no candidate works, `isValid()` becomes false,
 * `errorMessage()` says why, and the supervisor keeps retrying while the device is still
 * wanted; `pause(true)` stops both the stream and the retry loop. This machinery can be
 * disabled with `setAutoReconnect(false)`; `reconnect()` performs one explicit attempt.
 */
#include <Haruka/HarukaLib.hpp>
#include <Haruka/Core/HrkAudioPacket.hpp>
#include <Haruka/Core/HrkPlayable.hpp>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

/** @brief PortAudio's own struct tag for the callback time info; forward declared. */
struct PaStreamCallbackTimeInfo;

namespace Hrk {

/**
 * @brief True when this build links PortAudio and it can be initialized.
 *
 * Initializes PortAudio on first call and keeps the result for the process, because
 * initializing and terminating a host API per device is a race waiting to happen. A
 * caller that wants to run without audio branches on this instead of on a build macro.
 */
MH_HARUKA_API bool portAudioAvailable() noexcept;

/**
 * @brief Every output device this host offers, one line each.
 * @return `"<index>\\t<name> (<host API>)"` per device, in PortAudio's own order; empty when
 *         PortAudio is unavailable.
 *
 * Exists so a human can find out what to write into a `deviceIndex` or a name preference
 * instead of guessing. Indices are stable only for one session - they come from the order the
 * host API enumerated its devices in - so a *name* is the setting to write down.
 */
MH_HARUKA_API std::vector<std::string> outputDeviceNames();

/**
 * @brief One PortAudio output stream feeding a `Playable`.
 *
 * The device pulls in the graph's block size rather than PortAudio's buffer size: a
 * `Mixer` produces exactly its own `frameCount` per call, so the callback loops until the
 * device buffer is full or the graph runs dry. Whatever is not filled stays silent.
 */
class MH_HARUKA_API PortAudioDevice
{
private:
	/** @brief Stream handle; @c nullptr when the device is not valid. */
	std::atomic<void*> stream { nullptr };
	/** @brief The graph this device pulls from; may be empty. */
	sPlayable playable;
	/** @brief True while a replacement stream is being verified (callbacks stay silent). */
	std::atomic<bool> probing { false };
	/** @brief True while the caller wants the stream running, including during reconnect retries. */
	std::atomic<bool> desiredRunning { false };
	/** @brief Serializes stream replacement and pause transitions. */
	std::mutex controlMutex;
	/** @brief Supervisor thread that notices device loss and reconnects. */
	std::thread supervisorThread;
	/** @brief Requests the supervisor thread to leave its loop. */
	std::atomic<bool> supervisorStop { false };
	/** @brief Configured index, or -1 for automatic selection. */
	int requestedDeviceIndex = -1;
	/** @brief Configured preferred name substring, or empty for automatic selection. */
	std::string preferredDeviceName;
	/** @brief Successful automatic/manual device replacements. */
	std::atomic<unsigned long> reconnectCount { 0 };
	/** @brief Whether device loss triggers automatic re-selection. */
	std::atomic<bool> autoReconnectEnabled { true };
	/** @brief Callback-stall threshold in milliseconds. */
	std::atomic<unsigned int> stallTimeoutMs { 1500 };
	/**
	 * @brief Set while a caller holds the device lock (@ref lock).
	 *
	 * Read by the callback, which answers silence instead of touching @ref playable.
	 */
	std::atomic<bool> callbackBlocked;
	/** @brief Set by the callback while it is reading @ref playable. */
	std::atomic<bool> callbackRunning;
	/**
	 * @brief Callbacks entered so far; the evidence the device-selection probe waits for.
	 *
	 * Counted at the top of @ref pull, before the lock gate, so a blocked callback still
	 * proves the device is driving the stream. A host may read it to notice a device that
	 * stalled *after* it was chosen.
	 */
	std::atomic<unsigned long> callbackCount;
	/** @brief Sample rate the stream was opened with. */
	int sampleRate;
	/** @brief Channel count the stream was opened with. */
	uint8_t channelCount;
	/** @brief Frames per buffer the host asked for. */
	uint16_t framesPerBuffer;
	/**
	 * @brief PortAudio's index of the device that was actually chosen, or `-1`.
	 *
	 * Not necessarily the one that was requested: see the file block's device-selection
	 * section. `-1` means no device answered, in which case @ref error says why.
	 */
	std::atomic<int> chosenDevice { -1 };
	/** @brief `"name (host API)"` of @ref chosenDevice, for a host's start-up log. */
	std::string deviceLabel;
	/** @brief Why this device cannot be used; empty when it is valid. */
	std::string error;
	/** @brief True until `pause(false)` starts the stream; read by `isPaused()`. */
	std::atomic<bool> paused;

	/** @brief Fills @p frames frames of interleaved float samples under the lock. */
	void pull(float* destination, uintptr_t frames) noexcept;
	/** @brief Closes the current stream under @ref controlMutex. */
	void closeStreamLocked() noexcept;
	/**
	 * @brief Rebuilds candidates and opens a verified replacement under @ref controlMutex.
	 * @param startAfterOpen True when the replacement should be left running.
	 * @param initial True during construction, when the callback counter is reset.
	 * @return True when a stream was opened and verified.
	 */
	bool openReplacementLocked(bool startAfterOpen, bool initial);
	/**
	 * @brief Closes the current stream and attempts one replacement under @ref controlMutex.
	 * @param startAfterOpen True when the replacement should be left running.
	 * @return True when a replacement stream was opened.
	 */
	bool reconnectLocked(bool startAfterOpen);
	/** @brief Starts the supervisor thread when a valid stream exists and none is running. */
	void ensureSupervisorStarted() noexcept;
	/** @brief Background loop that watches the active stream and reconnects on loss. */
	void supervisorLoop() noexcept;

public:
	/**
	 * @brief Opens an output stream.
	 * @param sampleRate Sample rate to request, in Hz.
	 * @param channels Channel count to request.
	 * @param framesPerBuffer Buffer size to request, in frames per channel.
	 * @param deviceIndex PortAudio device to use, or `-1` to choose a working one.
	 * @param preferredName Case-insensitive substring of a device *name* to use instead of
	 *        choosing; ignored when @p deviceIndex is not `-1`.
	 *
	 * Never throws: a host with no sound card is a normal state, not an error. Check
	 * `isValid()` (or `errorMessage()`) afterwards. The stream is opened paused.
	 *
	 * A named device - by index or by @p preferredName - is used **as asked**, never replaced:
	 * a caller that names a sink wants that sink or a reason, not a different one. With
	 * neither set the constructor picks a device and verifies it delivers callbacks (see the
	 * file block's device-selection section).
	 */
	PortAudioDevice(int sampleRate, uint8_t channels, uint16_t framesPerBuffer,
					int deviceIndex = -1, std::string_view preferredName = {});
	/** @brief Stops and closes the stream. */
	~PortAudioDevice();

	PortAudioDevice(const PortAudioDevice&) = delete;
	PortAudioDevice& operator=(const PortAudioDevice&) = delete;
	PortAudioDevice(PortAudioDevice&&) = delete;
	PortAudioDevice& operator=(PortAudioDevice&&) = delete;

	/** @brief True when a stream is open and can be started. */
	bool isValid() const noexcept { return stream.load() != nullptr; }
	/** @brief Whether device loss triggers automatic re-selection. */
	bool autoReconnect() const noexcept { return autoReconnectEnabled.load(); }
	/** @brief Enables or disables automatic re-selection after device loss. */
	void setAutoReconnect(bool enabled) noexcept;
	/** @brief Callback-stall threshold in milliseconds. */
	unsigned int stallTimeoutMilliseconds() const noexcept { return stallTimeoutMs.load(); }
	/** @brief Sets the callback-stall threshold; values below 50 ms are clamped to 50. */
	void setStallTimeoutMilliseconds(unsigned int milliseconds) noexcept;
	/** @brief Number of successful device replacements since construction. */
	unsigned long reconnects() const noexcept { return reconnectCount.load(); }
	/** @brief Attempts one explicit stream replacement; returns whether a stream is valid afterwards. */
	bool reconnect();

	/** @brief Why the device is not valid; empty when it is. */
	const char* errorMessage() const noexcept { return error.c_str(); }

	/** @brief Blocks the callback; see the locking section of the file block. */
	void lock();
	/** @brief Releases the callback lock; must be called by the locking thread. */
	void unlock();

	/**
	 * @brief Starts or stops pulling from the graph.
	 * @param state True stops the stream, false starts it.
	 *
	 * A no-op on an invalid device, so a host that runs without audio keeps one code path.
	 */
	void pause(bool state);
	/** @brief True while the stream is not running. */
	bool isPaused() const noexcept { return paused.load(); }

	/** @brief The graph the callback pulls from. */
	sPlayable getPlayable() const;
	/** @brief Replaces the graph by sharing it. Take the lock before calling this. */
	void setPlayable(const sPlayable& value);
	/** @brief Replaces the graph by moving it. Take the lock before calling this. */
	void setPlayable(sPlayable&& value);

	/** @brief Sample rate the stream was opened with. */
	int getFreq() const noexcept { return sampleRate; }
	/** @brief Channel count the stream was opened with. */
	uint8_t getChannels() const noexcept { return channelCount; }
	/** @brief Buffer size in frames the stream was opened with. */
	uint16_t getSamples() const noexcept { return framesPerBuffer; }

	/** @brief PortAudio index of the device that was chosen, or `-1` when none was. */
	int deviceIndex() const noexcept { return chosenDevice.load(); }

	/**
	 * @brief `"name (host API)"` of the device that was chosen; empty when none was.
	 *
	 * Worth printing at start-up: an application that is silent because it is playing into
	 * the wrong sink should say which sink that is.
	 */
	const char* deviceName() const noexcept { return deviceLabel.c_str(); }

	/**
	 * @brief Callbacks entered so far.
	 *
	 * The evidence a host can poll to notice a device that stopped being pulled after it
	 * was chosen - the failure mode this class now also guards against at construction.
	 */
	unsigned long callbacks() const noexcept { return callbackCount.load(); }

	/**
	 * @brief PortAudio's callback: fills the device buffer from the graph.
	 * @param input Unused; the stream is opened output-only.
	 * @param output Interleaved `paFloat32` destination.
	 * @param frameCount Frames per channel PortAudio wants.
	 * @param timeInfo Unused.
	 * @param statusFlags Unused.
	 * @param userData The `PortAudioDevice` that owns the stream.
	 * @return `paContinue`, always: the stream runs until it is stopped or closed.
	 */
	static int streamCallback(const void* input, void* output, unsigned long frameCount,
				  const ::PaStreamCallbackTimeInfo* timeInfo,
				  unsigned long statusFlags, void* userData);
};

}
#endif // HRKPORTAUDIODEVICE_HPP
