#include "SoundPrepare.hpp"
#include "Log.hpp"
#include <Euphemy/Media/Audio/EuphSoundClip.hpp>
#include <exception>

namespace Sandbox {

Hrk::SoundBufferHandle prepareSound(Elv::Io::System& io, Hrk::Mixer* mixer,
									const std::string& path, double* seconds)
{
	Euph::Media::Audio::SoundClip clip;
	{
		Elv::Io::uDevice device;
		try {
			device = io.openUnique(path.c_str(), Elv::Io::Mode::READ);
		} catch (const std::exception& error) {
			Sandbox::log("Sound '%s' unavailable: %s", path.c_str(), error.what());
			return Hrk::SoundBufferHandle();
		}
		if (!device || !device->isValid()) {
			// A missing file is a normal state, not a failure: the script asked for a click
			// that this installation simply does not have.
			Sandbox::log("Sound '%s' not found; it stays silent", path.c_str());
			return Hrk::SoundBufferHandle();
		}
		clip = Euph::Media::Audio::SoundClip::load(std::move(device));
	}
	if (seconds != nullptr)
		*seconds = clip.duration();
	// `Hrk::SoundSource::outputTo()` throws on a channel or rate mismatch and it runs inside the
	// audio callback, so the conversion has to happen here, once.
	const Hrk::ChannelCount channels = mixer ? mixer->getChannelCount() : Hrk::ChannelCount(2);
	const Hrk::SampleRate rate = mixer ? mixer->getSampleRate() : Hrk::SampleRate(48000);
	if (clip.conformTo(channels, rate)) {
		Sandbox::log("Sound '%s': conformed to %u channel(s) at %u Hz", path.c_str(),
					 unsigned(channels.var), unsigned(rate.var));
	}
	return Hrk::makeSoundBuffer(clip.data(), clip.frameCount(), clip.channels(),
								clip.sampleRate());
}

} // namespace Sandbox
