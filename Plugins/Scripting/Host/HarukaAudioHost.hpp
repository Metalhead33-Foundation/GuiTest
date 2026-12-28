#ifndef MH_SCRIPTING_HOST_HARUKAAUDIOHOST_HPP
#define MH_SCRIPTING_HOST_HARUKAAUDIOHOST_HPP
/**
 * @file HarukaAudioHost.hpp
 * @brief Header-only host facade exposing high-level `Haruka` audio controls to scripts and Wasm.
 *
 * Strictly header-only so `libMhScriptingWasm.so` carries zero link dependency on `Haruka`.
 * Enforces PhysFS path sandboxing via `Binary::validateSandboxPath()` and delegates audio-device
 * locking to the embedder-supplied `withAudioLock` hook.
 */
#include <Elvavena/Io/ElvIoSystem.hpp>
#include <Haruka/Advanced/HrAudioScene.hpp>
#include <Haruka/Core/HrkMixer.hpp>
#include <Haruka/Core/HrkSoundPlayer.hpp>
#include <Haruka/FX/HrkEffectSlot.hpp>
#include <Haruka/IO/HrkModuleStreamer.hpp>
#include <Haruka/IO/HrkSoundStreamer.hpp>
#include <Scripting/Binary/SandboxIoGuard.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>

namespace Mh::Scripting::Host::HarukaAudio {

/** @brief Non-owning host pointers backing the `HarukaAudio` script module. */
struct Context {
	/** @brief Optional PhysFS-backed filesystem validated before opening clips. */
	Elv::Io::System* fileSystem = nullptr;
	/** @brief Optional mixer instance. */
	Hrk::Mixer* mixer = nullptr;
	/** @brief Optional one-shot sound player. */
	Hrk::SoundPlayer* soundPlayer = nullptr;
	/** @brief Optional 3D spatial audio scene. */
	Hrk::AudioScene* audioScene = nullptr;
	/** @brief Optional mutex wrapper executed around mixer/player mutations. */
	std::function<void(std::function<void()>)> withAudioLock;
	/** @brief Optional named `EffectSlot` chains exposed for wet/preset control. */
	std::map<std::string, Hrk::EffectSlot*> effectSlots;
	/** @brief Optional host hook applying a named preset to a named `EffectSlot`. */
	std::function<bool(std::string_view slotName, std::string_view presetName)> onEffectPreset;
};

/** @brief Returns a mutable reference to the active `HarukaAudio` host context pointer. */
inline Context*& activeHost() noexcept
{
	static Context* host = nullptr;
	return host;
}

/** @brief Installs the active `HarukaAudio` host context (must outlive script calls). */
inline void setHost(Context& host) noexcept
{
	activeHost() = &host;
}

/** @brief Clears the active `HarukaAudio` host context pointer. */
inline void clearHost() noexcept
{
	activeHost() = nullptr;
}

/** @brief Executes @p fn under the host's audio callback lock when configured. */
inline void runLocked(Context& c, std::function<void()> fn)
{
	if (c.withAudioLock) {
		c.withAudioLock(std::move(fn));
	} else {
		fn();
	}
}

/** @brief Sets master gain on the active `SoundPlayer` (clamped by Haruka to `>= 0`). */
inline void setMasterVolume(float volume)
{
	Context* c = activeHost();
	if (c == nullptr || c->soundPlayer == nullptr) return;
	runLocked(*c, [c, volume]() { c->soundPlayer->setMasterVolume(volume); });
}

/** @brief Returns current master gain on the active `SoundPlayer` (0 if absent). */
inline float masterVolume()
{
	const Context* c = activeHost();
	return (c != nullptr && c->soundPlayer != nullptr) ? c->soundPlayer->masterVolume() : 0.0f;
}

/** @brief Mutes or unmutes the active `SoundPlayer`. */
inline void setMuted(bool muted)
{
	Context* c = activeHost();
	if (c == nullptr || c->soundPlayer == nullptr) return;
	runLocked(*c, [c, muted]() { c->soundPlayer->setMuted(muted); });
}

/** @brief Returns whether the active `SoundPlayer` is muted. */
inline bool isMuted()
{
	const Context* c = activeHost();
	return c != nullptr && c->soundPlayer != nullptr && c->soundPlayer->muted();
}

/** @brief Updates the 3D `AudioScene` listener world position. */
inline void setListenerPosition(float x, float y, float z)
{
	Context* c = activeHost();
	if (c == nullptr || c->audioScene == nullptr) return;
	auto pose = c->audioScene->listener();
	pose.position = glm::vec3(x, y, z);
	c->audioScene->setListener(pose);
}

/** @brief Updates the 3D `AudioScene` listener forward and up axes. */
inline void setListenerForwardUp(float fx, float fy, float fz, float ux, float uy, float uz)
{
	Context* c = activeHost();
	if (c == nullptr || c->audioScene == nullptr) return;
	auto pose = c->audioScene->listener();
	pose.forward = glm::vec3(fx, fy, fz);
	pose.up = glm::vec3(ux, uy, uz);
	c->audioScene->setListener(pose);
}

/** @brief Returns the number of active spatial voices on the `AudioScene`. */
inline std::int32_t activeVoiceCount()
{
	const Context* c = activeHost();
	if (c == nullptr || c->audioScene == nullptr) return 0;
	return static_cast<std::int32_t>(c->audioScene->voiceCount());
}

/** @brief Stops all voices belonging to @p actorId and returns the number stopped. */
inline std::int32_t stopActor(std::uint64_t actorId)
{
	Context* c = activeHost();
	if (c == nullptr || c->audioScene == nullptr) return 0;
	return static_cast<std::int32_t>(c->audioScene->stopActor(actorId));
}

/** @brief Returns the number of effect stages in a named `EffectSlot` (`0` if absent). */
inline std::int32_t effectSlotStageCount(std::string slotName)
{
	const Context* c = activeHost();
	if (c == nullptr) return 0;
	const auto it = c->effectSlots.find(slotName);
	if (it == c->effectSlots.end() || it->second == nullptr) return 0;
	return static_cast<std::int32_t>(it->second->getEffectCount());
}

/** @brief Updates dry/wet mix of stage @p index on a named `EffectSlot` under the audio lock. */
inline bool setEffectSlotWet(std::string slotName, std::int32_t index, float wet)
{
	Context* c = activeHost();
	if (c == nullptr || index < 0) return false;
	const auto it = c->effectSlots.find(slotName);
	if (it == c->effectSlots.end() || it->second == nullptr) return false;
	bool ok = false;
	runLocked(*c, [slot = it->second, index, wet, &ok]() {
		ok = slot->setWet(static_cast<std::size_t>(index), wet);
	});
	return ok;
}

/** @brief Requests that the host apply named preset @p presetName to @p slotName. */
inline bool applyEffectPreset(std::string slotName, std::string presetName)
{
	Context* c = activeHost();
	if (c == nullptr || !c->onEffectPreset) return false;
	return c->onEffectPreset(slotName, presetName);
}

/** @brief Handle-backed script representation of a sandboxed audio cue reference. */
class SoundCueHandle {
public:
	/** @brief Validates @p path against the PhysFS sandbox rules and records it. */
	explicit SoundCueHandle(std::string path)
		: path_(std::move(path))
	{
		Binary::validateSandboxPath(path_);
	}

	/** @brief Returns the sanitized virtual path of this cue. */
	std::string path() const { return path_; }
	/** @brief Returns the cue's linear gain. */
	float volume() const noexcept { return volume_; }
	/** @brief Sets the cue's linear gain (clamped to `>= 0`). */
	void setVolume(float v) noexcept { volume_ = v < 0.0f ? 0.0f : v; }
	/** @brief Returns the cue's playback pitch multiplier. */
	float pitch() const noexcept { return pitch_; }
	/** @brief Sets the cue's playback pitch multiplier (clamped to `>= 0.01`). */
	void setPitch(float p) noexcept { pitch_ = p < 0.01f ? 0.01f : p; }
	/** @brief Returns whether the cue loops. */
	bool loop() const noexcept { return loop_; }
	/** @brief Enables or disables looping for the cue. */
	void setLoop(bool l) noexcept { loop_ = l; }

	/** @brief Queues a 3D spatial voice for @p actorId on the active `AudioScene`. */
	std::uint64_t playAt(std::uint64_t actorId, float x, float y, float z)
	{
		Context* c = activeHost();
		if (c == nullptr || c->audioScene == nullptr) return 0u;
		Hrk::VoiceParameters params;
		params.gain = volume_;
		params.pitch = pitch_;
		params.loop = loop_;
		const std::uint32_t soundId = static_cast<std::uint32_t>(std::hash<std::string>{}(path_) | 1u);
		return c->audioScene->playActorVoice(actorId, soundId, glm::vec3(x, y, z), params);
	}

private:
	std::string path_;
	float volume_ = 1.0f;
	float pitch_ = 1.0f;
	bool loop_ = false;
};

/** @brief Handle-backed decoded audio file streamer (`Hrk::SoundStreamer`) attached to the mixer. */
class SoundTrackHandle {
public:
	/** @brief Validates @p path and opens a `Hrk::SoundStreamer` from the active filesystem. */
	explicit SoundTrackHandle(std::string path)
	{
		Binary::validateSandboxPath(path);
		Context* c = activeHost();
		if (c == nullptr || c->mixer == nullptr || c->fileSystem == nullptr) {
			throw std::runtime_error("HarukaAudio.SoundTrack: mixer and filesystem are required");
		}
		Elv::Io::uDevice file = c->fileSystem->openUnique(path.c_str(), Elv::Io::Mode::READ);
		if (!file || !file->isValid()) {
			throw std::runtime_error("HarukaAudio.SoundTrack: could not open '" + path + "'");
		}
		streamer_ = Elv::Util::pmr_make_shared<Hrk::SoundStreamer>(
			std::pmr::get_default_resource(), std::move(file));
		if (!isValid()) {
			throw std::runtime_error("HarukaAudio.SoundTrack: could not parse '" + path + "'");
		}
	}

	/** @brief Detaches the streamer from the mixer under the host's audio lock. */
	~SoundTrackHandle()
	{
		Context* c = activeHost();
		if (attached_ && c != nullptr && c->mixer != nullptr && streamer_) {
			runLocked(*c, [this, c]() {
				c->mixer->getChildren().erase(streamer_.get());
			});
			attached_ = false;
		}
	}

	SoundTrackHandle(const SoundTrackHandle&) = delete;
	SoundTrackHandle& operator=(const SoundTrackHandle&) = delete;

	/** @brief Stores initial gain prior to @ref attachToMixer(). */
	void setInitialVolume(float v) noexcept { volume_ = v < 0.0f ? 0.0f : v; }
	/** @brief Stores initial loop flag prior to @ref attachToMixer(). */
	void setInitialRepeating(bool r) noexcept { initialRepeating_ = r; }
	/** @brief Stores initial playing flag prior to @ref attachToMixer(). */
	void setInitialPlaying(bool p) noexcept { initialPlaying_ = p; }

	/** @brief Configures playback state and attaches the streamer to the active mixer. */
	void attachToMixer()
	{
		Context* c = activeHost();
		if (c == nullptr || c->mixer == nullptr || !streamer_ || attached_) return;
		runLocked(*c, [this, c]() {
			streamer_->getState().setCursor(Hrk::FrameIndex(0));
			streamer_->getState().setRepeat(initialRepeating_);
			streamer_->getState().setPlayStatus(
				initialPlaying_ ? Hrk::PlayStatus::PLAYING : Hrk::PlayStatus::PAUSED);
			c->mixer->getChildren().emplace(streamer_.get(), volume_);
			attached_ = true;
		});
	}

	/** @brief Reports whether the underlying streamer decoded a valid stream header. */
	bool isValid() const noexcept
	{
		return streamer_
			&& streamer_->getSoundfile().getChannels().var > 0
			&& streamer_->getSoundfile().getFrameRate().var > 0;
	}
	/** @brief Returns whether playback status is `PLAYING`. */
	bool playing() const { return requireStreamer()->getState().getPlayStatus() == Hrk::PlayStatus::PLAYING; }
	/** @brief Switches between `PLAYING` and `PAUSED`. */
	void setPlaying(bool next)
	{
		requireStreamer()->getState().setPlayStatus(next ? Hrk::PlayStatus::PLAYING : Hrk::PlayStatus::PAUSED);
	}
	/** @brief Returns whether playback status is `PAUSED`. */
	bool paused() const { return requireStreamer()->getState().getPlayStatus() == Hrk::PlayStatus::PAUSED; }
	/** @brief Switches between `PAUSED` and `PLAYING`. */
	void setPaused(bool next)
	{
		requireStreamer()->getState().setPlayStatus(next ? Hrk::PlayStatus::PAUSED : Hrk::PlayStatus::PLAYING);
	}
	/** @brief Returns the numeric `Hrk::PlayStatus` code. */
	std::int32_t status() const { return static_cast<std::int32_t>(requireStreamer()->getState().getPlayStatus()); }
	/** @brief Returns the cached linear mixer gain. */
	float volume() const noexcept { return volume_; }
	/** @brief Updates both cached gain and the mixer's child entry. */
	void setVolume(float next)
	{
		volume_ = next < 0.0f ? 0.0f : next;
		Context* c = activeHost();
		if (c != nullptr && c->mixer != nullptr && streamer_) {
			runLocked(*c, [this, c]() {
				auto& children = c->mixer->getChildren();
				if (const auto it = children.find(streamer_.get()); it != children.end()) {
					it->second = volume_;
				}
			});
		}
	}
	/** @brief Returns whether repeating is enabled. */
	bool repeating() const { return requireStreamer()->getState().getRepeat(); }
	/** @brief Enables or disables repeating. */
	void setRepeating(bool next) { requireStreamer()->getState().setRepeat(next); }
	/** @brief Returns the playback cursor in frames. */
	double cursor() const { return static_cast<double>(requireStreamer()->getState().getCursor().var); }
	/** @brief Seeks the playback cursor in frames. */
	void setCursor(double frame)
	{
		requireStreamer()->getState().setCursor(Hrk::FrameIndex(static_cast<std::int64_t>(frame)));
	}
	/** @brief Stops playback. */
	void stop() { requireStreamer()->getState().setPlayStatus(Hrk::PlayStatus::STOPPED); }

private:
	Hrk::SoundStreamer* requireStreamer() const
	{
		if (!streamer_) {
			throw std::runtime_error("HarukaAudio.SoundTrack: streamer is not valid");
		}
		return streamer_.get();
	}

	Hrk::sSoundStreamer streamer_;
	float volume_ = 0.5f;
	bool initialRepeating_ = false;
	bool initialPlaying_ = true;
	bool attached_ = false;
};

/** @brief Handle-backed tracker module streamer (`Hrk::ModuleStreamer`) attached to the mixer. */
class ModuleTrackHandle {
public:
	/** @brief Validates @p path and opens a `Hrk::ModuleStreamer` from the active filesystem. */
	explicit ModuleTrackHandle(std::string path)
	{
		Binary::validateSandboxPath(path);
		Context* c = activeHost();
		if (c == nullptr || c->mixer == nullptr || c->fileSystem == nullptr) {
			throw std::runtime_error("HarukaAudio.ModuleTrack: mixer and filesystem are required");
		}
		Elv::Io::uDevice file = c->fileSystem->openUnique(path.c_str(), Elv::Io::Mode::READ);
		if (!file || !file->isValid()) {
			throw std::runtime_error("HarukaAudio.ModuleTrack: could not open '" + path + "'");
		}
		streamer_ = Elv::Util::pmr_make_shared<Hrk::ModuleStreamer>(
			std::pmr::get_default_resource(), std::move(file));
		if (!streamer_->isValid()) {
			throw std::runtime_error("HarukaAudio.ModuleTrack: could not parse '" + path + "'");
		}
	}

	/** @brief Detaches the streamer from the mixer under the host's audio lock. */
	~ModuleTrackHandle()
	{
		Context* c = activeHost();
		if (attached_ && c != nullptr && c->mixer != nullptr && streamer_) {
			runLocked(*c, [this, c]() {
				c->mixer->getChildren().erase(streamer_.get());
			});
			attached_ = false;
		}
	}

	ModuleTrackHandle(const ModuleTrackHandle&) = delete;
	ModuleTrackHandle& operator=(const ModuleTrackHandle&) = delete;

	/** @brief Stores initial gain prior to @ref attachToMixer(). */
	void setInitialVolume(float v) noexcept { volume_ = v < 0.0f ? 0.0f : v; }
	/** @brief Stores initial loop flag prior to @ref attachToMixer(). */
	void setInitialRepeating(bool r) noexcept { initialRepeating_ = r; }
	/** @brief Stores initial playing flag prior to @ref attachToMixer(). */
	void setInitialPlaying(bool p) noexcept { initialPlaying_ = p; }

	/** @brief Configures playback state and attaches the streamer to the active mixer. */
	void attachToMixer()
	{
		Context* c = activeHost();
		if (c == nullptr || c->mixer == nullptr || !streamer_ || attached_) return;
		runLocked(*c, [this, c]() {
			streamer_->getState().setCursor(Hrk::FrameIndex(0));
			streamer_->getState().setRepeat(initialRepeating_);
			streamer_->getState().setPlayStatus(
				initialPlaying_ ? Hrk::PlayStatus::PLAYING : Hrk::PlayStatus::PAUSED);
			c->mixer->getChildren().emplace(streamer_.get(), volume_);
			attached_ = true;
		});
	}

	/** @brief Reports whether the underlying streamer is valid. */
	bool isValid() const noexcept { return streamer_ && streamer_->isValid(); }
	/** @brief Returns whether playback status is `PLAYING`. */
	bool playing() const { return requireStreamer()->getState().getPlayStatus() == Hrk::PlayStatus::PLAYING; }
	/** @brief Switches between `PLAYING` and `PAUSED`. */
	void setPlaying(bool next)
	{
		requireStreamer()->getState().setPlayStatus(next ? Hrk::PlayStatus::PLAYING : Hrk::PlayStatus::PAUSED);
	}
	/** @brief Returns whether playback status is `PAUSED`. */
	bool paused() const { return requireStreamer()->getState().getPlayStatus() == Hrk::PlayStatus::PAUSED; }
	/** @brief Switches between `PAUSED` and `PLAYING`. */
	void setPaused(bool next)
	{
		requireStreamer()->getState().setPlayStatus(next ? Hrk::PlayStatus::PAUSED : Hrk::PlayStatus::PLAYING);
	}
	/** @brief Returns the numeric `Hrk::PlayStatus` code. */
	std::int32_t status() const { return static_cast<std::int32_t>(requireStreamer()->getState().getPlayStatus()); }
	/** @brief Returns the cached linear mixer gain. */
	float volume() const noexcept { return volume_; }
	/** @brief Updates both cached gain and the mixer's child entry. */
	void setVolume(float next)
	{
		volume_ = next < 0.0f ? 0.0f : next;
		Context* c = activeHost();
		if (c != nullptr && c->mixer != nullptr && streamer_) {
			runLocked(*c, [this, c]() {
				auto& children = c->mixer->getChildren();
				if (const auto it = children.find(streamer_.get()); it != children.end()) {
					it->second = volume_;
				}
			});
		}
	}
	/** @brief Returns whether repeating is enabled. */
	bool repeating() const { return requireStreamer()->getState().getRepeat(); }
	/** @brief Enables or disables repeating. */
	void setRepeating(bool next) { requireStreamer()->getState().setRepeat(next); }
	/** @brief Returns the playback cursor in frames. */
	double cursor() const { return static_cast<double>(requireStreamer()->getState().getCursor().var); }
	/** @brief Seeks the playback cursor in frames. */
	void setCursor(double frame)
	{
		requireStreamer()->getState().setCursor(Hrk::FrameIndex(static_cast<std::int64_t>(frame)));
	}
	/** @brief Stops playback. */
	void stop() { requireStreamer()->getState().setPlayStatus(Hrk::PlayStatus::STOPPED); }

private:
	Hrk::ModuleStreamer* requireStreamer() const
	{
		if (!streamer_) {
			throw std::runtime_error("HarukaAudio.ModuleTrack: streamer is not valid");
		}
		return streamer_.get();
	}

	Hrk::sModuleStreamer streamer_;
	float volume_ = 0.5f;
	bool initialRepeating_ = false;
	bool initialPlaying_ = true;
	bool attached_ = false;
};

} // namespace Mh::Scripting::Host::HarukaAudio

#endif // MH_SCRIPTING_HOST_HARUKAAUDIOHOST_HPP
