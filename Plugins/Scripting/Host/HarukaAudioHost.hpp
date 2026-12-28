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
#include <Scripting/Binary/SandboxIoGuard.hpp>

#include <cstdint>
#include <functional>
#include <string>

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

	/** @brief Queues a 3D spatial voice for @p actorId on the active `AudioScene`. */
	std::uint64_t playAt(std::uint64_t actorId, float x, float y, float z)
	{
		Context* c = activeHost();
		if (c == nullptr || c->audioScene == nullptr) return 0u;
		Hrk::VoiceParameters params;
		params.gain = volume_;
		const std::uint32_t soundId = static_cast<std::uint32_t>(std::hash<std::string>{}(path_) | 1u);
		return c->audioScene->playActorVoice(actorId, soundId, glm::vec3(x, y, z), params);
	}

private:
	std::string path_;
	float volume_ = 1.0f;
};

} // namespace Mh::Scripting::Host::HarukaAudio

#endif // MH_SCRIPTING_HOST_HARUKAAUDIOHOST_HPP
