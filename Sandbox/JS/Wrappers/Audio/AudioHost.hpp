#ifndef SANDBOX_JS_WRAPPERS_AUDIO_HOST_HPP
#define SANDBOX_JS_WRAPPERS_AUDIO_HOST_HPP
/**
 * @file AudioHost.hpp
 * @brief Native host bridge backing the generated `Audio` QuickJS module.
 *
 * Uses @ref Sandbox::JsAudio::AudioLockPolicy (wrapping `Sandbox::AudioLock`) so mutating mixer
 * calls and teardown stay synchronised with Haruka's realtime audio callback thread.
 */
#include <AudioLock.hpp>
#include <Log.hpp>
#include <ScriptHost.hpp>
#include <SoundPrepare.hpp>
#include <Haruka/Core/HrkSoundPlayer.hpp>
#include <Haruka/IO/HrkModuleStreamer.hpp>
#include <Haruka/IO/HrkSoundBuffer.hpp>
#include <cstdint>
#include <exception>
#include <stdexcept>
#include <string>
#include <utility>

namespace Sandbox::JsAudio {

/// @brief Returns or sets the active script host pointer for `Audio`.
inline Sandbox::ScriptHost*& activeHost() noexcept
{
	static Sandbox::ScriptHost* host = nullptr;
	return host;
}

/// @brief Installs the active script host pointer for `Audio`.
/// @param host Script host outliving the JS context.
inline void setHost(Sandbox::ScriptHost& host) noexcept
{
	activeHost() = &host;
}

/// @brief Lock policy acquiring `Sandbox::AudioLock` on the active audio device.
struct AudioLockPolicy {
	/** @brief RAII guard wrapping `Sandbox::AudioLock`. */
	struct Guard {
		/** @brief Underlying audio callback lock. */
		Sandbox::AudioLock lock;
		/** @brief Constructs a guard for @p device. @param device Output device or null. */
		explicit Guard(Sandbox::AudioDevice* device) : lock(device) {}
	};

	/// @brief Acquires the audio callback lock for the active host.
	/// @return Scoped lock guard.
	static Guard acquire()
	{
		Sandbox::ScriptHost* host = activeHost();
		return Guard(host != nullptr ? host->audio : nullptr);
	}
};

/// @brief Native handle backing generated `Audio.Sound` wrappers.
class SoundHandle {
public:
	/// @brief Decodes and prepares a one-shot sound clip from @p path.
	/// @param path Virtual filesystem path to the audio clip.
	/// @throws std::runtime_error When the audio host is unavailable.
	explicit SoundHandle(std::string path)
	{
		Sandbox::ScriptHost* host = activeHost();
		if (host == nullptr) {
			throw std::runtime_error("Audio.Sound: the audio system is not available");
		}
		try {
			buffer_ = Sandbox::prepareSound(host->io, host->mixer.get(), path, &seconds_);
		} catch (const std::exception& error) {
			Sandbox::log("Sound '%s' could not be decoded: %s", path.c_str(), error.what());
			buffer_ = Hrk::SoundBufferHandle();
		}
	}

	/// @brief Reports whether the decoded sound buffer is valid.
	/// @return True when playable.
	bool isValid() const noexcept { return buffer_.valid(); }

	/// @brief Returns the linear gain applied to voices started by this sound.
	/// @return Volume gain.
	float volume() const noexcept { return volume_; }

	/// @brief Updates the linear gain applied to future voices.
	/// @param next Volume gain.
	void setVolume(float next) noexcept { volume_ = next; }

	/// @brief Returns the decoded clip duration in seconds.
	/// @return Duration in seconds.
	double duration() const noexcept { return seconds_; }

	/// @brief Starts a one-shot voice under `AudioLock`.
	/// @return True when a voice was started.
	bool play()
	{
		Sandbox::ScriptHost* host = activeHost();
		if (buffer_.valid() && host != nullptr && host->soundPlayer != nullptr) {
			Sandbox::AudioLock lock(host->audio);
			return host->soundPlayer->play(buffer_, volume_);
		}
		return false;
	}

private:
	Hrk::SoundBufferHandle buffer_;
	float volume_ = 1.0f;
	double seconds_ = 0.0;
};

/// @brief Native handle backing generated `Audio.Module` wrappers.
class ModuleHandle {
public:
	/// @brief Opens and parses a tracker module from @p path.
	/// @param path Virtual filesystem path to the module file.
	/// @throws std::runtime_error When the mixer is unavailable or loading fails.
	explicit ModuleHandle(std::string path)
	{
		Sandbox::ScriptHost* host = activeHost();
		if (host == nullptr || !host->mixer) {
			throw std::runtime_error("Audio.Module: the mixer is not available");
		}
		Elv::Io::uDevice file = host->io.openUnique(path.c_str(), Elv::Io::Mode::READ);
		if (!file || !file->isValid()) {
			throw std::runtime_error("Audio.Module: could not open '" + path + "'");
		}
		streamer_ = Elv::Util::pmr_make_shared<Hrk::ModuleStreamer>(
			std::pmr::get_default_resource(), std::move(file));
		if (!streamer_->isValid()) {
			throw std::runtime_error("Audio.Module: could not parse '" + path + "'");
		}
	}

	/// @brief Unlinks the streamer from the mixer under `AudioLock`.
	~ModuleHandle()
	{
		Sandbox::ScriptHost* host = activeHost();
		if (attached_ && host != nullptr && host->mixer && streamer_) {
			Sandbox::AudioLock lock(host->audio);
			host->mixer->getChildren().erase(streamer_.get());
			attached_ = false;
		}
	}

	ModuleHandle(const ModuleHandle&) = delete;
	ModuleHandle& operator=(const ModuleHandle&) = delete;

	/// @brief Stores initial volume prior to @ref attachToMixer().
	/// @param v Initial gain.
	void setInitialVolume(float v) noexcept { volume_ = v; }

	/// @brief Stores initial loop flag prior to @ref attachToMixer().
	/// @param r True to repeat.
	void setInitialRepeating(bool r) noexcept { initialRepeating_ = r; }

	/// @brief Stores initial playing flag prior to @ref attachToMixer().
	/// @param p True to start playing immediately.
	void setInitialPlaying(bool p) noexcept { initialPlaying_ = p; }

	/// @brief Configures playback state and attaches the streamer to the mixer under `AudioLock`.
	void attachToMixer()
	{
		Sandbox::ScriptHost* host = activeHost();
		if (host == nullptr || !host->mixer || !streamer_ || attached_) return;
		Sandbox::AudioLock lock(host->audio);
		streamer_->getState().setCursor(Hrk::FrameIndex(0));
		streamer_->getState().setRepeat(initialRepeating_);
		streamer_->getState().setPlayStatus(
			initialPlaying_ ? Hrk::PlayStatus::PLAYING : Hrk::PlayStatus::PAUSED);
		host->mixer->getChildren().emplace(streamer_.get(), volume_);
		attached_ = true;
	}

	/// @brief Reports whether the streamer is valid.
	/// @return True when valid.
	bool isValid() const noexcept { return streamer_ && streamer_->isValid(); }

	/// @brief Returns whether the module is currently playing.
	/// @return True when status is `PLAYING`.
	bool playing() const
	{
		return requireStreamer()->getState().getPlayStatus() == Hrk::PlayStatus::PLAYING;
	}

	/// @brief Toggles between `PLAYING` and `PAUSED`.
	/// @param next True for `PLAYING`, false for `PAUSED`.
	void setPlaying(bool next)
	{
		requireStreamer()->getState().setPlayStatus(
			next ? Hrk::PlayStatus::PLAYING : Hrk::PlayStatus::PAUSED);
	}

	/// @brief Returns whether the module is currently paused.
	/// @return True when status is `PAUSED`.
	bool paused() const
	{
		return requireStreamer()->getState().getPlayStatus() == Hrk::PlayStatus::PAUSED;
	}

	/// @brief Toggles between `PAUSED` and `PLAYING`.
	/// @param next True for `PAUSED`, false for `PLAYING`.
	void setPaused(bool next)
	{
		requireStreamer()->getState().setPlayStatus(
			next ? Hrk::PlayStatus::PAUSED : Hrk::PlayStatus::PLAYING);
	}

	/// @brief Returns the numeric `Hrk::PlayStatus` code.
	/// @return Integer status code.
	std::int32_t status() const
	{
		return static_cast<std::int32_t>(requireStreamer()->getState().getPlayStatus());
	}

	/// @brief Returns the cached linear mixer gain.
	/// @return Volume gain.
	float volume() const noexcept { return volume_; }

	/// @brief Updates both cached gain and the mixer's child entry.
	/// @param next Linear volume gain.
	void setVolume(float next)
	{
		volume_ = next;
		Sandbox::ScriptHost* host = activeHost();
		if (host != nullptr && host->mixer && streamer_) {
			auto& children = host->mixer->getChildren();
			if (const auto child = children.find(streamer_.get()); child != children.end()) {
				child->second = next;
			}
		}
	}

	/// @brief Returns whether repeating is enabled.
	/// @return True when looping.
	bool repeating() const { return requireStreamer()->getState().getRepeat(); }

	/// @brief Enables or disables repeating.
	/// @param next True to loop.
	void setRepeating(bool next) { requireStreamer()->getState().setRepeat(next); }

	/// @brief Returns the playback cursor in frames.
	/// @return Cursor frame index as `double`.
	double cursor() const { return static_cast<double>(requireStreamer()->getState().getCursor().var); }

	/// @brief Seeks the playback cursor in frames.
	/// @param frame Target frame index as `double`.
	void setCursor(double frame)
	{
		requireStreamer()->getState().setCursor(Hrk::FrameIndex(static_cast<std::int64_t>(frame)));
	}

	/// @brief Stops playback and rewinds the cursor.
	void stop()
	{
		requireStreamer()->getState().setPlayStatus(Hrk::PlayStatus::STOPPED);
	}

private:
	Hrk::ModuleStreamer* requireStreamer() const
	{
		if (!streamer_) {
			throw std::runtime_error("Audio.Module: the module is not valid");
		}
		return streamer_.get();
	}

	Hrk::sModuleStreamer streamer_;
	float volume_ = 0.5f;
	bool initialRepeating_ = false;
	bool initialPlaying_ = true;
	bool attached_ = false;
};

} // namespace Sandbox::JsAudio

#endif // SANDBOX_JS_WRAPPERS_AUDIO_HOST_HPP
