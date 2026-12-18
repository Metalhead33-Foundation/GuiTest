\page mod_haruka Haruka

# Haruka

![Mascot](Haruka.jpg)

Haruka is the audio engine of MhLib. It provides a pull-based audio graph: `Playable`
nodes write frames into an output packet, and mixers, panners, resamplers and streamers
compose those nodes. Decoding is delegated to Euphemy (libsndfile, libopenmpt,
libsamplerate).

**Status: partial.** The graph primitives, the streamers, the effect chain and a PortAudio
output device work; there is no listener/3D model yet (see the TODO list).

## Build and consumption

| Item | Value |
|---|---|
| qmake target | `Haruka` (`TEMPLATE = lib`, `CONFIG += shared c++2a`, no Qt) |
| Export macro | `MH_HARUKA_EXPORT` while building, `MH_HARUKA_API` for consumers |
| Consumer hook | `include(Haruka/Haruka.pri)` adds the include path and `-lHaruka` |
| Dependency | Elvavena (includes), Euphemy (codec types, resampler, FFT convolution), libsndfile, libsamplerate, libopenmpt; PortAudio is **optional** - `Haruka.pro` links it and defines `MH_HAS_PORTAUDIO` when `pkg-config --exists portaudio-2.0` succeeds, and without it `IO/HrkPortAudioDevice.cpp` compiles to an unavailable device instead (the io_uring pattern from Euphemy) |

`HarukaLib.hpp` currently only defines the export macro; there is no single umbrella
header that includes every Haruka component.

## Implemented

### `Core/` - graph nodes and DSP

| Header | Contents |
|---|---|
| `HrkAudioPacket.hpp` | `Input`/`Output` packet types, `PlayStatus`, `InterleavingType`, `SAMPLE_RATE_DONT_CARE` and the re-exported frame/sample types |
| `HrkPlayable.hpp` | `Playable` - the abstract pull-based node (`outputTo(Output&)`) |
| `HrkProxyPlayable.hpp` | `ProxyPlayable` - base for nodes that wrap another playable, with non-owning and `shared_ptr`-owning targets |
| `HrkMixer.hpp` / `.cpp` | `Mixer` - mixes child playables by linear gain using a double-buffered PMR scratch buffer; validates channel count, sample rate and interleaving |
| `HrkMatrixPanner.hpp` / `.cpp` | `MatrixPanner` - caller-editable in/out channel matrix with editable coefficients |
| `HrkAmbisonicPanner.hpp` / `.cpp` | `AmbisonicPanner` - derives four speaker gains (LF/LB/RF/RB) from polar position (`theta`, `phi`, inverse distance) |
| `HrkResampler.hpp` / `.cpp` | `Resampler` - proxy node that resamples its source through Euphemy's `FullResampler` (libsamplerate) |
| `HrkSoundPlayer.hpp` / `.cpp` | `SoundPlayer` - owns the short-lived voices a mixer plays: `play()` starts one `SoundSource` per call and registers it with the mixer, `update()` retires the voices whose buffer ran out, `setMasterVolume()`/`setMuted()` rewrite the child gains in place, `stopAll()` empties the mixer. It is not a decoder and not a resampler; a caller hands it a buffer that already matches the mixer format, because `SoundSource::outputTo()` throws on a mismatch from the audio callback. Every mutator has to be called under the device lock |
| `HrkAudioError.hpp` / `.cpp` | `ChannelCountMismatchError`, `SamplerateMismatchError`, `InterleavingMismatchError` |

### `IO/` - playback state and streamers

| Header | Contents |
|---|---|
| `HrkSoundBuffer.hpp` / `.cpp` | `SoundBufferMetadata`, the intrusive reference-counted `SoundBufferHandle` and `makeSoundBuffer()`, the one place that allocates a slab and copies interleaved frames plus metadata into it. The handle is the intrusive, reference-counted `Elv::Util::IntrusiveArray<float, SoundBufferMetadata, 32>`, so it can be shared with a live voice without copying the samples |
| `HrAudioScene.hpp` / `.cpp` | Listener/3D boundary: `AudioVector` helpers, `ListenerPose`, `VoiceParameters`, `ActorVoice` and `AudioScene` (`setListener`, `playActorVoice` with lowest-priority-then-oldest stealing, `moveActor`, `stopActor`/`noteActorDestroyed`, `gainOf` linear radius attenuation, `panOf` lateral pan, `setMaxVoices`); `[audio][listener]`, `[audio][voices]` |
| `HrkWaveMetadata.hpp` / `.cpp` | `WaveLoopInfo`, `parseWaveLoopInfo` (RIFF `smpl` chunk: `start`, exclusive `end + 1`, `playCount`; malformed/missing → invalid) and `waveFrameAfterLoop` (wraps a frame position into the loop, bounded by the buffer length); `[audio][wave]` |
| `HrkPlaybackState.hpp` / `.cpp` | `PlaybackState` - cursor, play status and repeat flag |
| `HrkPlaybackStatePlayable.hpp` / `.cpp` | `PlaybackStatePlayable` - combines `Playable` with `IHasPlaybackState` |
| `HrkSoundSource.hpp` / `.cpp` | `SoundSource` - plays an in-memory `SoundBufferHandle`, honouring cursor/repeat and validating the output format |
| `HrkRingBufferedStreamer.hpp` / `.cpp` | `RingBufferedStreamer` - base for pull-based decoders with a seekable ring buffer and decoder/state-cursor synchronisation. The sample storage is `Elv::Util::ContiguousRingBuffer<float>`; the class keeps only decoder/source state |
| `HrkSoundStreamer.hpp` / `.cpp` | `SoundStreamer` - `RingBufferedStreamer` backed by `Euph::Media::Audio::SoundFile` (libsndfile) |
| `HrkModuleStreamer.hpp` / `.cpp` | `ModuleStreamer` - `RingBufferedStreamer` backed by `Euph::Media::Audio::ModuleRenderer` (libopenmpt); `isValid()` exposes whether the underlying module parsed |
| `HrkPortAudioDevice.hpp` / `.cpp` | `PortAudioDevice` - one PortAudio output stream that pulls a `Playable` from its callback, plus `portAudioAvailable()` and `outputDeviceNames()`. The stream opens **paused**, `lock()`/`unlock()` give the "the callback is not running" guarantee through two atomics (so the audio thread never blocks, and a `pause()` issued under the lock cannot deadlock), and `isValid()`/`errorMessage()` report a missing host API, a missing sound card or a build without PortAudio instead of throwing. Device choice is **verified and routed**: a candidate is accepted only after it has produced a real callback (`Pa_GetDefaultOutputDevice()` can name a PCM that opens, starts, reports itself active and never calls back), and the session mixer's PCMs are preferred over `sysdefault`/`hw:`, which reach the card without entering PipeWire, PulseAudio or a JACK graph. `deviceIndex`/`preferredName` pin a sink, `deviceIndex()`/`deviceName()` say what was chosen, `callbacks()` lets a host notice a device that stalls later |

### `FX/` - the effect chain

| Header | Contents |
|---|---|
| `HrkAudioEffect.hpp` | `Effect` - block-oriented processing contract: one `process(const ModificationStream&)` call per chunk, plus `getRequiredInterleaving()` so the slot knows whether it must deinterlace |
| `HrkSampleLevelEffect.hpp` | `SampleLevelEffect<Functor>` and `makeSampleLevelEffect()` - adapts a per-sample functor into a block effect without a virtual call per sample |
| `HrkClampEffect.hpp` | `FX::Clamp` / `FX::ClampEffect` - normalizing hard limiter (`sign(in) * min(abs(in), level) / level`) |
| `HrkCrushEffect.hpp` | `FX::Crush` / `FX::CrushEffect` - quantization ("bit crush") into a fixed step count |
| `HrkEffectSlot.hpp` / `.cpp` | `EffectSlot` - `ProxyPlayable` that pulls its source through a serial dry/wet effect chain; contiguous `std::pmr` storage, cached planar requirement, fixed scratch buffers, interleaved *and* channel-planar output |
| `HrkImpulseResponse.hpp` | `ImpulseResponse` - channel-planar float storage with an explicit sample rate (replaces `fftconvolver::IrBuffer`) |
| `HrkImpulseGenerator.hpp` / `.cpp` | `createLowpassFilter()`, `createHighpassFilter()`, `createBandpassFilter()`, `createBandrejectFilter()`, `createDelay()` - offline Blackman-windowed-sinc kernel synthesis |
| `HrkConvolver.hpp` / `.cpp` | `Convolver` - one Euphemy `FFTConvolver` per channel, driven by per-channel impulse responses (reverb, cabinet, delay, filters) |

## TODOs and known gaps

- [ ] Only PortAudio. There is no ALSA/PulseAudio/JACK backend of its own. Device *selection*
      exists - the constructor verifies a candidate delivers callbacks and prefers routed sinks
      (`pulse`/`pipewire`/`jack`) over `sysdefault` and `hw:`, `preferredName`/`deviceIndex` pin
      one, and `outputDeviceNames()` lists them - but there is no re-selection when a device
      disappears (PortAudio reports it as a stream error the callback cannot act on;
      `callbacks()` stops advancing, which is all a host can observe today) and no automatic
      move to the next candidate at run time.
- [ ] No dedicated reverb/echo node. `FX::Convolver` plus `FX::createDelay()` and the
      filter generators cover the building blocks, but feedback loops and a "reverb"
      preset are not modelled.
- [ ] `EffectSlot` has no automatic makeup gain and no ramp on `wet` changes; a mixing
      console built on it must smooth `wet` itself to avoid zipper noise.
- [ ] No listener or 3D scene graph. `AmbisonicPanner` and `MatrixPanner` take manual
      gains/angles; there is no source/listener position model.
- [ ] `Mixer` requires every child to match its own channel count, sample rate and
      interleaving (it throws on mismatch). Automatic per-child resampling is not
      implemented; insert a `Resampler` node manually.
- [ ] Test coverage is limited to `testAudioEffects()` in `Sandbox` (effect chain,
      dry/wet blending, planar routing, IR generation, convolution). Panners,
      resampler, streamers and source playback are still untested.
- [ ] No public umbrella header; consumers include individual `Haruka/...` headers.
