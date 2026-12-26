# Audio graph and 3D sound {#doc_tutorial_audio}

*Haruka in practice: pull-based mixing, SFX and tracker music, DSP effect slots, 3D spatial audio, HRTF, and RAM budgets*

Status: guide - Audience: developers integrating \ref mod_haruka for sound effects, streaming
music, DSP effects, spatial 3D audio, and memory-budgeted playback.

## 1. Document map

| Section | What you build |
|---|---|
| §2 | The pull-based graph model and why format conforming happens upfront |
| §3 | Standing up `Mixer`, `SoundPlayer`, `SoundStreamer`, `ModuleStreamer`, and `PortAudioDevice` |
| §4 | Serial dry/wet DSP chains with `FX::EffectSlot`, `Reverb`, and `Convolver` |
| §5 | 3D spatial audio with `AudioScene`, Doppler, `.mhr` HRTF, and acoustic seams |
| §6 | Sharing RAM ceilings with Euphemy via `AudioMemoryBudget` |
| §7 | References |

## 2. Pull-based mixing and strict formats

Every Haruka node implements `Hrk::Playable::outputTo(Hrk::Output&)` — the audio device *pulls*
samples from the root `Mixer`, which pulls from its attached children. `Mixer` is intentionally
strict: mismatched channel counts, sample rates, or interleaving throw from the callback rather
than silently resampling inside a real-time thread.

Conform every in-memory SFX clip **once at load time** using Euphemy's `SoundClip`:

```cpp
#include <Euphemy/Media/Audio/EuphSoundClip.hpp>
#include <Haruka/IO/HrkSoundBuffer.hpp>

// Load and conform to the mixer's exact format off the audio thread.
Euph::Media::Audio::SoundClip clip = loadSoundClipFromIo(io, "/sfx/click.wav");
clip.conformTo(targetSampleRate, targetChannels); // resamples + maps channels in one pass

Hrk::SoundBufferHandle handle = Hrk::makeSoundBuffer(
    clip.frames(), targetChannels, targetSampleRate, audioBudget);
```

## 3. Opening output, SFX and music streamers

Keep member declaration order identical to `Sandbox/GameSystem.hpp`: `mixer`, then
`soundPlayer` (voices unregister from the mixer in their destructor), then `audioDevice`
(stops the callback thread before either dies):

```cpp
#include <Haruka/Core/HrkMixer.hpp>
#include <Haruka/Core/HrkSoundPlayer.hpp>
#include <Haruka/IO/HrkModuleStreamer.hpp>
#include <Haruka/IO/HrkPortAudioDevice.hpp>
#include <Haruka/IO/HrkSoundStreamer.hpp>

auto mixer = std::make_shared<Hrk::Mixer>(48000u, 2u, Hrk::InterleavingType::Interleaved);
auto soundPlayer = std::make_shared<Hrk::SoundPlayer>(mixer);
auto audioDevice = std::make_unique<Hrk::PortAudioDevice>(mixer, preferredDeviceName);

// Always lock the device before mutating the mixer, SoundPlayer, or any streamer:
{
    audioDevice->lock();
    soundPlayer->setMasterVolume(0.8f);
    soundPlayer->play(clickBuffer, 1.0f);
    audioDevice->unlock();
}

// Stream tracker music (MOD/S3M/XM/IT via libopenmpt) or compressed audio (OGG/WAV/FLAC):
auto music = std::make_shared<Hrk::ModuleStreamer>(/* stream device */);
if (music->isValid()) {
    audioDevice->lock();
    mixer->addChild(music);
    audioDevice->unlock();
}
```

Two operational notes from `Sandbox`:

- **`PortAudioDevice` never throws on a headless box.** When no audio backend exists,
  `isValid()` is `false` and `lock()`/`unlock()` become safe no-ops.
- **Hot-unplug recovery is built in.** The supervisor thread detects stalled streams and
  reconnects automatically (preferring `pipewire`/`pulse`/`jack`/`dmix` over raw `hw:`).
- **RIFF loop metadata:** `Hrk::parseWaveLoopInfo()` reads `smpl` loop points for ambient beds
  and engine hums.

## 4. DSP effect chains with `FX::EffectSlot`

Wrap any `Playable` in `Hrk::FX::EffectSlot` to apply a serial chain of dry/wet effects with
click-free parameter ramps and automatic makeup gain:

- **Filters and EQ:** `FX::BiquadFilter` (RBJ low/high/bandpass, notch, shelf, peak) and
  4-band `FX::Equalizer`.
- **Time and modulation:** `FX::Echo` (feedback + damping + two-tap stereo), `FX::Chorus`,
  `FX::Flanger`, `FX::RingModulator`.
- **Dynamics and grit:** `FX::Compressor`, `FX::Distortion`, `FX::ClampEffect`,
  `FX::CrushEffect`.
- **Space:** algorithmic `FX::Reverb` (with `ReverbPreset`: `SmallRoom`, `Room`, `Hall`,
  `Cathedral`, `Plate`, `Spring`) and FFT convolution via `FX::createReverbImpulseResponse()`
  + `FX::Convolver`.
- **Custom per-sample DSP:** `FX::makeSampleLevelEffect(lambda)` avoids a virtual call per
  sample.

Call `slot->setWet(effectIndex, targetWet, rampSeconds)` to crossfade smoothly when a player
walks from outdoors into a cave.

## 5. 3D spatial audio, Doppler and HRTF

`Hrk::AudioScene` (`HrAudioScene.hpp`) models listener poses, actor voices, distance curves
(`Inverse`, `InverseClamped`, `Linear`, `LinearClamped`, `Exponent`, `ExponentClamped`),
directional cones, priority-based voice stealing, and OpenAL-style Doppler shifts
(`computeDopplerShift()`):

```cpp
#include <Haruka/Advanced/HrAudioScene.hpp>
#include <Haruka/Advanced/HrkHrtfRenderer.hpp>
#include <Haruka/IO/HrHrtfDataset.hpp>

Hrk::AudioScene scene;
scene.setDistanceModel(Hrk::DistanceModel::InverseClamped);
scene.setListener({ cameraPos, cameraVel, cameraForward, cameraUp });

const auto voiceId = scene.playActorVoice({ emitterPos, emitterVel, 1.0f, /*priority*/ 5 });
scene.advance(deltaTime);

const float gain = scene.gainOf(voiceId);
const float pitch = scene.pitchOf(voiceId); // includes Doppler
```

For headphone binaural rendering, load an OpenAL Soft `.mhr` dataset (`MinPHR02`/`MinPHR03`) via
`Hrk::loadMhr()`, construct `Hrk::HrtfRenderer`, and insert `Hrk::BinauralPanner` into the
graph. For wall occlusion and early reflections, plug your game's ray-tracing solver into
`Hrk::GeometricAcoustics` (`scene.setAcousticSolver()`), which returns lowpass cutoffs, direct
gain, and reverb send mapped directly onto `BiquadFilter` and `Reverb`.

## 6. Bounding audio RAM

Pass a `Hrk::AudioMemoryBudget*` (wrapping Euphemy's `ResourceRegistry` / `ResidencyManager`)
to `Mixer`, `Resampler`, `EffectSlot`, `ImpulseResponse`, streamers, and `makeSoundBuffer()`.
Every PMR audio allocation then charges both `BudgetKind::CpuBytes` and
`BudgetKind::AudioBytes`, letting audio and textures share one combined RAM ceiling.

## 7. References

- \ref doc_tutorial_game_roadmap — where audio initializes and tears down in `GameSystem`.
- \ref doc_asset_streaming — shared `ResourceRegistry` and `ResidencyManager` budgets.
- \ref doc_sdk_roadmap — engine-vs-game acoustic solver boundary.
- \ref doc_reuse — `ContiguousRingBuffer`, `SoundClip`, and `DataStream` reuse inventory.
- \ref mod_haruka, \ref mod_euphemy — full header tables, codec lists, and remaining gaps.
