#include "HrkAcousticDsp.hpp"

namespace Hrk {

AcousticQuery makeAcousticQuery(const AudioScene& scene, std::uint64_t serial)
{
	AcousticQuery query;
	query.listener = scene.listener();
	for (const ActorVoice& voice : scene.voices()) {
		if (voice.serial != serial) continue;
		query.actor = voice.actor;
		query.sound = voice.sound;
		query.position = voice.position;
		query.velocity = voice.velocity;
		query.direction = voice.parameters.direction;
		query.gain = scene.gainOf(serial);
		query.distance = scene.distanceOf(serial);
		return query;
	}
	query.gain = 0.0f;
	return query;
}

} // namespace Hrk
