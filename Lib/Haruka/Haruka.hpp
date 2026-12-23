#ifndef HARUKA_HPP
#define HARUKA_HPP
/**
 * @file Haruka.hpp
 * @brief Public umbrella header for every Haruka audio engine component.
 *
 * Consumers can include this one header instead of listing `Core/`, `FX/`, `IO/` and
 * `Advanced/` headers individually. `HarukaLib.hpp` remains the export-macro-only header
 * that the individual headers include, so it can still be used by code that only needs
 * `MH_HARUKA_API` and a forward declaration.
 */
#include <Haruka/HarukaLib.hpp>

#include <Haruka/Advanced/HrAudioScene.hpp>
#include <Haruka/Advanced/HrkAudioAccelerator.hpp>
#include <Haruka/Advanced/HrkAcousticDsp.hpp>
#include <Haruka/Advanced/HrkDoppler.hpp>
#include <Haruka/Advanced/HrkSpatialRenderer.hpp>
#include <Haruka/Advanced/HrkHrtfRenderer.hpp>

#include <Haruka/Core/HrkAmbisonicPanner.hpp>
#include <Haruka/Core/HrkAudioError.hpp>
#include <Haruka/Core/HrkAudioPacket.hpp>
#include <Haruka/Core/HrkMatrixPanner.hpp>
#include <Haruka/Core/HrkMixer.hpp>
#include <Haruka/Core/HrkPlayable.hpp>
#include <Haruka/Core/HrkProxyPlayable.hpp>
#include <Haruka/Core/HrkResampler.hpp>
#include <Haruka/Core/HrkSoundPlayer.hpp>

#include <Haruka/FX/HrkAudioEffect.hpp>
#include <Haruka/FX/HrkBiquadFilter.hpp>
#include <Haruka/FX/HrkChorus.hpp>
#include <Haruka/FX/HrkCompressor.hpp>
#include <Haruka/FX/HrkDistortion.hpp>
#include <Haruka/FX/HrkEqualizer.hpp>
#include <Haruka/FX/HrkFlanger.hpp>
#include <Haruka/FX/HrkModulatedDelay.hpp>
#include <Haruka/FX/HrkRingModulator.hpp>
#include <Haruka/FX/HrkClampEffect.hpp>
#include <Haruka/FX/HrkConvolver.hpp>
#include <Haruka/FX/HrkCrushEffect.hpp>
#include <Haruka/FX/HrkEcho.hpp>
#include <Haruka/FX/HrkEffectSlot.hpp>
#include <Haruka/FX/HrkImpulseGenerator.hpp>
#include <Haruka/FX/HrkImpulseResponse.hpp>
#include <Haruka/FX/HrkReverb.hpp>
#include <Haruka/FX/HrkSampleLevelEffect.hpp>

#include <Haruka/IO/HrAudioBudget.hpp>
#include <Haruka/IO/HrkModuleStreamer.hpp>
#include <Haruka/IO/HrkPlaybackState.hpp>
#include <Haruka/IO/HrkPlaybackStatePlayable.hpp>
#include <Haruka/IO/HrkPortAudioDevice.hpp>
#include <Haruka/IO/HrkRingBufferedStreamer.hpp>
#include <Haruka/IO/HrkSoundBuffer.hpp>
#include <Haruka/IO/HrkSoundSource.hpp>
#include <Haruka/IO/HrkSoundStreamer.hpp>
#include <Haruka/IO/HrHrtfDataset.hpp>
#include <Haruka/IO/HrkWaveMetadata.hpp>

#endif // HARUKA_HPP
