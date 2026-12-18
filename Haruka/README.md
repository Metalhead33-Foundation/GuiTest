\page mod_haruka Haruka

# Haruka

![Mascot](Haruka.jpg)

Haruka is the audio engine of MhLib. It provides a pull-based audio graph: `Playable`
nodes write frames into an output packet, and mixers, panners, resamplers and streamers
compose those nodes. Decoding is delegated to Euphemy (libsndfile, libopenmpt,
libsamplerate) and the standalone spatial/effect layers sit above the graph.

**Status: implemented.** The graph primitives, streamers, the effect chain (biquads,
feedback echo, algorithmic and convolution reverb, filtering/impulse generators), the
advanced listener/source scene with Doppler, and the PortAudio output device with runtime
device re-selection are in place.

## Build and consumption

| Item | Value |
|---|---|
| qmake target | `Haruka` (`TEMPLATE = lib`, `CONFIG += shared c++2a`, no Qt) |
| Export macro | `MH_HARUKA_EXPORT` while building, `MH_HARUKA_API` for consumers |
| Consumer hook | `include(Haruka/Haruka.pri)` adds the include path and `-lHaruka` |
| Public umbrella | `Haruka/Haruka.hpp` includes every public header; `HarukaLib.hpp` remains the export-macro-only header that individual headers include |
| Dependency | Elvavena (includes), Euphemy (codec types, resampler, FFT convolution), GLM (vectors), libsndfile, libsamplerate, libopenmpt; PortAudio is **optional** - `Haruka.pro` links it and defines `MH_HAS_PORTAUDIO` when `pkg-config --exists portaudio-2.0` succeeds, and without it `IO/HrkPortAudioDevice.cpp` compiles to an unavailable device instead |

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
| `HrkSoundPlayer.hpp` / `.cpp` | `SoundPlayer` - owns the short-lived voices a mixer plays: `play()`, `update()`, `setMasterVolume()`/`setMuted()`, `stopAll()`; every mutator has to be called under the device lock |
| `HrkAudioError.hpp` / `.cpp` | `ChannelCountMismatchError`, `SamplerateMismatchError`, `InterleavingMismatchError` |

### `Advanced/` - spatial scene and Doppler

| Header | Contents |
|---|---|
| `HrAudioScene.hpp` / `.cpp` | Listener/source model over `glm::vec3`: `ListenerPose`, `VoiceParameters`, `ActorVoice`, `AudioScene` and the OpenAL-inspired `DistanceModel` curves (`None`, `Inverse`, `InverseClamped`, `Linear`, `LinearClamped`, `Exponent`, `ExponentClamped`, plus the legacy linear `radius` fade). Voices carry position, velocity, gain, priority, direction and cone angles; `playActorVoice` steals lowest-priority/oldest voices, `moveActor`/`setActorVelocity`/`advance` update motion, `gainOf`/`panOf`/`coneGainOf`/`distanceOf`/`dopplerPitchOf`/`pitchOf` produce mixing parameters, and `setAcousticSolver()`/`acousticOf()` expose the host-supplied acoustic query seam. `[audio][listener]`, `[audio][voices]`, `[audio][spatial]` |
| `HrkDoppler.hpp` / `.cpp` | `DopplerConfig`, `DopplerResult`, `computeDopplerShift()` and `dopplerPitch()`: OpenAL's projected-velocity formula with configurable speed of sound and Doppler factor |
| `HrkSpatialRenderer.hpp` / `.cpp` | HRTF/binaural extension seam: `SpatialSourceState`/`SpatialRenderRequest`, `BinauralRenderer` (`configure`/`reset`/`render`), `makeSpatialRenderRequest()` and the `BinauralPanner` `ProxyPlayable` node that pulls a source through a host-supplied renderer and writes stereo interleaved or planar output |
| `HrkAcousticDsp.hpp` / `.cpp` | Geometric-acoustics/occlusion extension seam: `AcousticQuery`, `AcousticResponse` (direct gain, direct lowpass/highpass cutoffs, reverb send, optional traced reflection `ImpulseResponse`), `GeometricAcoustics`, `NullGeometricAcoustics` and `makeAcousticQuery()`; the response values map directly onto `FX::BiquadFilter`, `FX::Reverb` and `FX::Convolver` |

### `FX/` - the effect chain

| Header | Contents |
|---|---|
| `HrkAudioEffect.hpp` | `Effect` - block-oriented processing contract: one `process(const ModificationStream&)` call per chunk, plus `getRequiredInterleaving()` so the slot knows whether it must deinterlace |
| `HrkSampleLevelEffect.hpp` | `SampleLevelEffect<Functor>` and `makeSampleLevelEffect()` - adapts a per-sample functor into a block effect without a virtual call per sample |
| `HrkBiquadFilter.hpp` / `.cpp` | `BiquadType`, `BiquadCoefficients`, `makeBiquad()` (RBJ cookbook) and `BiquadFilter` - per-channel lowpass, highpass, bandpass, band-reject, allpass, peak, low-shelf and high-shelf filters with live coefficient re-design |
| `HrkClampEffect.hpp` | `FX::Clamp` / `FX::ClampEffect` - normalizing hard limiter (`sign(in) * min(abs(in), level) / level`) |
| `HrkCrushEffect.hpp` | `FX::Crush` / `FX::CrushEffect` - quantization ("bit crush") into a fixed step count |
| `HrkEcho.hpp` / `.cpp` | `FX::Echo` - per-channel feedback delay line with `delay`, `feedback`, `damping` (one-pole low-pass in the feedback path) and stereo delay offset |
| `HrkReverb.hpp` / `.cpp` | `FX::Reverb` - Schroeder/Freeverb-style parallel damped comb filters and allpass diffusers with pre-delay, `decaySeconds`, `roomSize`, `damping`, `diffusion` and `gain`; `ReverbPreset`, `reverbPresetParameters()` and `createReverbImpulseResponse()` synthesize convolution reverb impulse responses for `FX::Convolver` (`SmallRoom`, `Room`, `Hall`, `Cathedral`, `Plate`, `Spring`) |
| `HrkEffectSlot.hpp` / `.cpp` | `EffectSlot` - `ProxyPlayable` that pulls its source through a serial dry/wet effect chain; contiguous `std::pmr` storage, cached planar requirement, fixed scratch buffers, interleaved *and* channel-planar output, per-entry `wet` ramps with `setWet(index, wet, rampSeconds)` / `setWetRampTime()`, manual `makeupGain` and smoothed `automaticMakeup` level compensation |
| `HrkImpulseResponse.hpp` | `ImpulseResponse` - channel-planar float storage with an explicit sample rate (replaces `fftconvolver::IrBuffer`) |
| `HrkImpulseGenerator.hpp` / `.cpp` | `createLowpassFilter()`, `createHighpassFilter()`, `createBandpassFilter()`, `createBandrejectFilter()`, `createDelay()` - offline Blackman-windowed-sinc kernel synthesis |
| `HrkConvolver.hpp` / `.cpp` | `Convolver` - one Euphemy `FFTConvolver` per channel, driven by per-channel impulse responses (reverb, cabinet, delay, filters) |

### `IO/` - playback state and streamers

| Header | Contents |
|---|---|
| `HrkSoundBuffer.hpp` / `.cpp` | `SoundBufferMetadata`, the intrusive reference-counted `SoundBufferHandle` and `makeSoundBuffer()`; the handle is `Elv::Util::IntrusiveArray<float, SoundBufferMetadata, 32>` |
| `HrkWaveMetadata.hpp` / `.cpp` | `WaveLoopInfo`, `parseWaveLoopInfo` (RIFF `smpl` chunk: `start`, exclusive `end + 1`, `playCount`; malformed/missing -> invalid) and `waveFrameAfterLoop`; `[audio][wave]` |
| `HrkPlaybackState.hpp` / `.cpp` | `PlaybackState` - cursor, play status and repeat flag |
| `HrkPlaybackStatePlayable.hpp` / `.cpp` | `PlaybackStatePlayable` - combines `Playable` with `IHasPlaybackState` |
| `HrkSoundSource.hpp` / `.cpp` | `SoundSource` - plays an in-memory `SoundBufferHandle`, honouring cursor/repeat and validating the output format |
| `HrkRingBufferedStreamer.hpp` / `.cpp` | `RingBufferedStreamer` - base for pull-based decoders with a seekable ring buffer and decoder/state-cursor synchronisation; storage is `Elv::Util::ContiguousRingBuffer<float>` |
| `HrkSoundStreamer.hpp` / `.cpp` | `SoundStreamer` - `RingBufferedStreamer` backed by `Euph::Media::Audio::SoundFile` (libsndfile) |
| `HrkModuleStreamer.hpp` / `.cpp` | `ModuleStreamer` - `RingBufferedStreamer` backed by `Euph::Media::Audio::ModuleRenderer` (libopenmpt); `isValid()` exposes whether the underlying module parsed |
| `HrkPortAudioDevice.hpp` / `.cpp` | `PortAudioDevice` - one PortAudio output stream that pulls a `Playable` from its callback, plus `portAudioAvailable()` and `outputDeviceNames()`. The stream opens **paused**, `lock()`/`unlock()` give the "callback is not running" guarantee through two atomics, and `isValid()`/`errorMessage()` report a missing host API, sound card or PortAudio build. Device choice is **verified and routed**: candidates must deliver a callback, routed session sinks (`pipewire`/`pulse`/`jack`/`dmix`) are preferred over `sysdefault`/`hw:`, and `deviceIndex`/`preferredName` pin one. A supervisor thread watches `Pa_IsStreamActive` and callback progress while the device is wanted; on device loss it closes the stream, rebuilds the same candidate policy without the lost sink first, verifies and resumes the replacement (or leaves `isValid()` false with `errorMessage()` while retrying). `reconnects()`, `autoReconnect()`/`setAutoReconnect()` and `stallTimeoutMilliseconds()`/`setStallTimeoutMilliseconds()` expose and control the policy |


## Deliberate design boundaries

- **PortAudio is the backend, not a missing backend.** PortAudio provides Haruka's
  ALSA/PulseAudio/JACK/Windows/macOS host-API coverage through one abstract callback
  interface. Reimplementing each OS backend here would duplicate that abstraction and
  lose PortAudio's device enumeration and routing logic; the only real gap was runtime
  device loss, which the supervisor/reconnect path above now covers.
- **`Mixer` stays strict about format.** Automatically inserting a `Resampler`, panner or
  channel converter under every child would hide latency, state lifetime, channel layout
  and quality policy inside the mixer. The explicit `Resampler`, `MatrixPanner` and
  `SoundClip::conformTo()` helpers keep those choices visible; a higher-level component or
  the embedder can build a conforming mixer on top of them.
- **The advanced scene is parametric, with explicit DSP seams.** `AudioScene` models
  listener/source poses, distance curves, cones and Doppler; HRTF/binaural rendering and
  ray-traced occlusion/reflections are host-supplied DSP through `BinauralRenderer` /
  `BinauralPanner` and `GeometricAcoustics` / `AudioScene::acousticOf()`. There is no
  built-in HRTF database or ray tracer, but no graph surgery or ad-hoc hook is needed to
  plug one in: a renderer gets the block plus listener/source state, and a solver returns
  direct gain/filter cutoffs, a reverb send and an optional reflection impulse response.

## TODOs and known gaps

- [ ] The runtime re-selection path is covered by contract/API tests; a real
      hot-unplug/daemon-restart integration test is not part of CI.
