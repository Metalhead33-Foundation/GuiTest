#ifndef SANDBOX_SOUNDPREPARE_HPP
#define SANDBOX_SOUNDPREPARE_HPP
/**
 * @file SoundPrepare.hpp
 * @brief Decodes a sound file from the virtual filesystem into a mixer-ready buffer.
 *
 * Both `Audio.Sound` (`JS/Wrappers/Audio/JsSound.cpp`) and the demo voices
 * (`GameSystem`'s head demos) need the same three steps: open the file through the mounted
 * filesystem, decode it and conform it to the mixer's channel count and rate, then wrap it in a
 * `Hrk::SoundBufferHandle`. The helper lives here so the two callers do not each carry a copy.
 */
#include <Elvavena/Io/ElvIoSystem.hpp>
#include <Haruka/Core/HrkMixer.hpp>
#include <Haruka/IO/HrkSoundBuffer.hpp>
#include <string>

namespace Sandbox {

/**
 * @brief Decodes a file and conforms it to the mixer's format.
 * @param io Mounted filesystem the path resolves against.
 * @param mixer Mixer whose channel count and rate the clip is conformed to; null means stereo
 *        at 48 kHz.
 * @param path Virtual path of the file.
 * @param seconds Receives the clip's length in seconds; may be null.
 * @return The buffer; invalid when the file is missing or unreadable (logged, not thrown).
 */
[[nodiscard]] Hrk::SoundBufferHandle prepareSound(Elv::Io::System& io, Hrk::Mixer* mixer,
		const std::string& path, double* seconds = nullptr);

} // namespace Sandbox

#endif // SANDBOX_SOUNDPREPARE_HPP
