#ifndef SANDBOX_AUDIOLOCK_HPP
#define SANDBOX_AUDIOLOCK_HPP
/**
 * @file AudioLock.hpp
 * @brief The one synchronisation point between a script and the audio callback.
 *
 * `Hrk::Mixer`, `Hrk::PlaybackState` and `Hrk::SoundPlayer` are plain containers: the
 * device callback reads them from its own realtime thread and nothing inside them locks.
 * Whoever mutates the graph - a script inserting a module, starting a one-shot or toggling
 * playback - therefore has to hold the device lock, and `Hrk::PortAudioDevice::lock()`
 * is what promises the callback is not running.
 *
 * This file used to be `HarukaContext.hpp`, whose other half opened an SDL audio device.
 * The device is `Hrk::PortAudioDevice` now (Haruka's own, optional-dependency PortAudio
 * output), so only the guard is left and it is named for what it does.
 *
 * @section sandbox_audio_lock_null Why a null device is legal
 *
 * A build for a machine with no sound card is a normal state, not an error: Haruka's device
 * reports `isValid() == false` and its `lock()`/`unlock()` are no-ops. This guard mirrors
 * that, so every call site stays branch-free instead of asking whether audio exists before
 * touching the mixer.
 */
#include <Haruka/IO/HrkPortAudioDevice.hpp>

namespace Sandbox {

/** @brief The output device that pulls the graph; the type every script wrapper locks. */
using AudioDevice = Hrk::PortAudioDevice;

/**
 * @brief Scoped lock over the audio callback.
 *
 * The lock is not recursive and must be taken and released on the same thread, which is why
 * the intended spelling is a scoped object in the mutating function rather than a pair of
 * calls the caller has to remember to balance.
 */
class AudioLock
{
public:
	/**
	 * @brief Locks @p device when it is not null.
	 * @param device Device whose callback is held off, or null for no audio.
	 */
	explicit AudioLock(AudioDevice* device) : device(device)
	{
		if (device != nullptr) device->lock();
	}
	/// @brief Releases the lock when one was taken.
	~AudioLock()
	{
		if (device != nullptr) device->unlock();
	}
	AudioLock(const AudioLock&) = delete;
	AudioLock& operator=(const AudioLock&) = delete;

private:
	/// @brief Device whose callback is held off; may be null.
	AudioDevice* device;
};

} // namespace Sandbox

#endif // SANDBOX_AUDIOLOCK_HPP
