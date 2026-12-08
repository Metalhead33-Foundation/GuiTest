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
 */
#include <Haruka/HarukaLib.hpp>
#include <Haruka/Core/HrkAudioPacket.hpp>
#include <Haruka/Core/HrkPlayable.hpp>
#include <atomic>
#include <cstdint>
#include <string>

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
	void* stream = nullptr;
	/** @brief The graph this device pulls from; may be empty. */
	sPlayable playable;
	/**
	 * @brief Set while a caller holds the device lock (@ref lock).
	 *
	 * Read by the callback, which answers silence instead of touching @ref playable.
	 */
	std::atomic<bool> callbackBlocked;
	/** @brief Set by the callback while it is reading @ref playable. */
	std::atomic<bool> callbackRunning;
	/** @brief Sample rate the stream was opened with. */
	int sampleRate;
	/** @brief Channel count the stream was opened with. */
	uint8_t channelCount;
	/** @brief Frames per buffer the host asked for. */
	uint16_t framesPerBuffer;
	/** @brief Why this device cannot be used; empty when it is valid. */
	std::string error;
	/** @brief True until `pause(false)` starts the stream; read by `isPaused()`. */
	std::atomic<bool> paused;

	/** @brief Fills @p frames frames of interleaved float samples under the lock. */
	void pull(float* destination, uintptr_t frames) noexcept;

public:
	/**
	 * @brief Opens an output stream.
	 * @param sampleRate Sample rate to request, in Hz.
	 * @param channels Channel count to request.
	 * @param framesPerBuffer Buffer size to request, in frames per channel.
	 *
	 * Never throws: a host with no sound card is a normal state, not an error. Check
	 * `isValid()` (or `errorMessage()`) afterwards. The stream is opened paused.
	 */
	PortAudioDevice(int sampleRate, uint8_t channels, uint16_t framesPerBuffer);
	/** @brief Stops and closes the stream. */
	~PortAudioDevice();

	PortAudioDevice(const PortAudioDevice&) = delete;
	PortAudioDevice& operator=(const PortAudioDevice&) = delete;
	PortAudioDevice(PortAudioDevice&&) = delete;
	PortAudioDevice& operator=(PortAudioDevice&&) = delete;

	/** @brief True when a stream is open and can be started. */
	bool isValid() const noexcept { return stream != nullptr; }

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
