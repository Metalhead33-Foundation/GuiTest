\page mod_haruka Haruka

# Haruka

![Mascot](Haruka.jpg)

Haruka is the audio engine of MhLib. It provides a pull-based audio graph: `Playable`
nodes write frames into an output packet, and mixers, panners, resamplers and streamers
compose those nodes. Decoding is delegated to Euphemy (libsndfile, libopenmpt,
libsamplerate) and the standalone spatial/effect layers sit above the graph.

**Status: implemented.** The graph primitives, streamers, the effect chain (biquads,
modulated-delay chorus/flanger, compressor, four-band equalizer, distortion, ring
modulator, feedback echo with two-tap mode, algorithmic/convolution reverb, filtering/
impulse generators), the advanced listener/source scene with Doppler and EFX-style
directivity/air controls, `.mhr` HRTF loading/rendering, and the PortAudio output device
with runtime device re-selection are in place.

## Build and consumption

| Item | Value |
|---|---|
| qmake target | `Haruka` (`TEMPLATE = lib`, `CONFIG += shared c++2a`, no Qt) |
| Export macro | `MH_HARUKA_EXPORT` while building, `MH_HARUKA_API` for consumers |
| Consumer hook | `include(Lib/Haruka/Haruka.pri)` adds the include path and `-lHaruka` |
| Public umbrella | `Lib/Haruka/Haruka.hpp` includes every public header; `HarukaLib.hpp` remains the export-macro-only header that individual headers include |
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
| `HrkHrtfRenderer.hpp` / `.cpp` | `HrtfRenderer` - `BinauralRenderer` implementation over an `HrtfDataset`: direction-to-azimuth/elevation mapping, nearest-distance field and HRIR/delay interpolation, per-ear FIR convolution, fractional propagation delay, sample-rate validation and resettable per-source state |
| `HrkAudioAccelerator.hpp` | Optional embedder-supplied acceleration factory seam: `AudioAccelerator` and `NullAudioAccelerator` for future GPU/out-of-tree backends without a Kaldi dependency in core Haruka |
| `HrkAcousticDsp.hpp` / `.cpp` | Geometric-acoustics/occlusion extension seam: `AcousticQuery`, `AcousticResponse` (direct gain/HF, direct lowpass/highpass cutoffs, reverb send, reflection gain, optional traced reflection `ImpulseResponse`, fixed `AcousticPath` list), `GeometricAcoustics`, `NullGeometricAcoustics` and `makeAcousticQuery()`; the response values map directly onto `FX::BiquadFilter`, `FX::Reverb` and `FX::Convolver` |

### `FX/` - the effect chain

| Header | Contents |
|---|---|
| `HrkAudioEffect.hpp` | `Effect` - block-oriented processing contract: one `process(const ModificationStream&)` call per chunk, plus `getRequiredInterleaving()` so the slot knows whether it must deinterlace |
| `HrkSampleLevelEffect.hpp` | `SampleLevelEffect<Functor>` and `makeSampleLevelEffect()` - adapts a per-sample functor into a block effect without a virtual call per sample |
| `HrkBiquadFilter.hpp` / `.cpp` | `BiquadType`, `BiquadCoefficients`, `makeBiquad()` (RBJ cookbook) and `BiquadFilter` - per-channel lowpass, highpass, bandpass, band-reject, allpass, peak, low-shelf and high-shelf filters with live coefficient re-design and optional double-precision state for extreme Q/low frequencies |
| `HrkModulatedDelay.hpp` / `.cpp` | `LfoWaveform`, `sampleLfo()` and `ModulatedDelay` - shared fractional delay line / stereo-phase LFO core used by Chorus and Flanger |
| `HrkChorus.hpp` / `.cpp` | `FX::Chorus` - EFX-style chorus (waveform, phase, rate, depth, feedback, delay) over `ModulatedDelay` |
| `HrkFlanger.hpp` / `.cpp` | `FX::Flanger` - short feedback-modulated delay flanger with EFX-style parameters over `ModulatedDelay` |
| `HrkCompressor.hpp` / `.cpp` | `FX::Compressor` - stereo-linked threshold/ratio compressor with attack, release, soft knee and makeup gain |
| `HrkEqualizer.hpp` / `.cpp` | `FX::Equalizer` - four-band low-shelf/peak/peak/high-shelf equalizer built from `BiquadFilter` sections |
| `HrkDistortion.hpp` / `.cpp` | `FX::Distortion` - pre-lowpass, three-stage waveshaper, output band-pass EQ and gain |
| `HrkRingModulator.hpp` / `.cpp` | `FX::RingModulator` - sine/saw/square carrier multiplication with optional high-pass cleanup |
| `HrkClampEffect.hpp` | `FX::Clamp` / `FX::ClampEffect` - normalizing hard limiter (`sign(in) * min(abs(in), level) / level`) |
| `HrkCrushEffect.hpp` | `FX::Crush` / `FX::CrushEffect` - quantization ("bit crush") into a fixed step count |
| `HrkEcho.hpp` / `.cpp` | `FX::Echo` - per-channel feedback delay line with `delay`, `feedback`, `damping` (one-pole low-pass in the feedback path), stereo delay offset and optional two-tap mode (`lrDelay`, `spread` alternating hard pan) |
| `HrkReverb.hpp` / `.cpp` | `FX::Reverb` - Schroeder/Freeverb-style parallel damped comb filters and allpass diffusers with pre-delay, `decaySeconds`, `roomSize`, `damping`, `diffusion`, `gain`, density, early/late gains and delays, LF/HF decay ratios and reference frequencies, modulation, cyclic echo and `lateReverbGain`; `ReverbPreset`, `reverbPresetParameters()` and `createReverbImpulseResponse()` synthesize convolution reverb impulse responses for `FX::Convolver` (`SmallRoom`, `Room`, `Hall`, `Cathedral`, `Plate`, `Spring`) |
| `HrkEffectSlot.hpp` / `.cpp` | `EffectSlot` - `ProxyPlayable` that pulls its source through a serial dry/wet effect chain; contiguous `std::pmr` storage, cached planar requirement, fixed scratch buffers, interleaved *and* channel-planar output, per-entry `wet` ramps with `setWet(index, wet, rampSeconds)` / `setWetRampTime()`, manual `makeupGain` and smoothed `automaticMakeup` level compensation |
| `HrkImpulseResponse.hpp` | `ImpulseResponse` - channel-planar float storage with an explicit sample rate (replaces `fftconvolver::IrBuffer`) |
| `HrkImpulseGenerator.hpp` / `.cpp` | `createLowpassFilter()`, `createHighpassFilter()`, `createBandpassFilter()`, `createBandrejectFilter()`, `createDelay()` - offline windowed-sinc kernel synthesis with selectable `Blackman` (default), `Hamming`, `Hann` and `Kaiser` windows |
| `HrkConvolver.hpp` / `.cpp` | `Convolver` - one Euphemy `FFTConvolver` per channel, driven by per-channel impulse responses (reverb, cabinet, delay, filters) |

### `IO/` - playback state and streamers

| Header | Contents |
|---|---|
| `HrkSoundBuffer.hpp` / `.cpp` | `SoundBufferMetadata`, the intrusive reference-counted `SoundBufferHandle` and `makeSoundBuffer()`; the handle is `Elv::Util::IntrusiveArray<float, SoundBufferMetadata, 32>`; an optional `AudioMemoryBudget` reserves the sample slab before allocation and returns it with the last handle |
| `HrAudioBudget.hpp` / `.cpp` | `AudioMemoryBudget` (`AudioAssetStreamer` alias) bridges Haruka audio allocations to Euphemy `ResourceRegistry`/`ResidencyManager`: every audio reservation charges `BudgetKind::CpuBytes` and `BudgetKind::AudioBytes`, shares a combined CPU ceiling with non-audio assets, and returns `AudioMemoryReservation` RAII leases; `RingBufferedStreamer` accounts and updates its ring allocation on configure/resize |
| `HrHrtfDataset.hpp` / `.cpp` | `HrtfDataset`, `HrtfField`, `parseMhr()`, `loadMhr()` - `.mhr` OpenAL Soft HRTF dataset loader for both legacy `MinPHR02` (16/24-bit, sample delays) and current `MinPHR03` (packed 24-bit, 6.2 fixed-point delays), using `Elv::Io::DataStream<Little>` and `Elv::Io::Device`/`Elv::Io::System` |
| `HrkWaveMetadata.hpp` / `.cpp` | `WaveLoopInfo`, `parseWaveLoopInfo` (RIFF `smpl` chunk: `start`, exclusive `end + 1`, `playCount`; malformed/missing -> invalid) and `waveFrameAfterLoop`; `[audio][wave]` |
| `HrkPlaybackState.hpp` / `.cpp` | `PlaybackState` - cursor, play status and repeat flag |
| `HrkPlaybackStatePlayable.hpp` / `.cpp` | `PlaybackStatePlayable` - combines `Playable` with `IHasPlaybackState` |
| `HrkSoundSource.hpp` / `.cpp` | `SoundSource` - plays an in-memory `SoundBufferHandle`, honouring cursor/repeat and validating the output format |
| `HrkRingBufferedStreamer.hpp` / `.cpp` | `RingBufferedStreamer` - base for pull-based decoders with a seekable ring buffer and decoder/state-cursor synchronisation; storage is `Elv::Util::ContiguousRingBuffer<float>` |
| `HrkSoundStreamer.hpp` / `.cpp` | `SoundStreamer` - `RingBufferedStreamer` backed by `Euph::Media::Audio::SoundFile` (libsndfile) |
| `HrkModuleStreamer.hpp` / `.cpp` | `ModuleStreamer` - `RingBufferedStreamer` backed by `Euph::Media::Audio::ModuleRenderer` (libopenmpt); `isValid()` exposes whether the underlying module parsed |
| `HrkPortAudioDevice.hpp` / `.cpp` | `PortAudioDevice` - one PortAudio output stream that pulls a `Playable` from its callback, plus `portAudioAvailable()` and `outputDeviceNames()`. The stream opens **paused**, `lock()`/`unlock()` give the "callback is not running" guarantee through two atomics, and `isValid()`/`errorMessage()` report a missing host API, sound card or PortAudio build. Device choice is **verified and routed**: candidates must deliver a callback, routed session sinks (`pipewire`/`pulse`/`jack`/`dmix`) are preferred over `sysdefault`/`hw:`, and `deviceIndex`/`preferredName` pin one. A supervisor thread watches `Pa_IsStreamActive` and callback progress while the device is wanted; on device loss it closes the stream, rebuilds the same candidate policy without the lost sink first, verifies and resumes the replacement (or leaves `isValid()` false with `errorMessage()` while retrying). `reconnects()`, `autoReconnect()`/`setAutoReconnect()` and `stallTimeoutMilliseconds()`/`setStallTimeoutMilliseconds()` expose and control the policy |


### Audio RAM budget

Audio is not free: `SoundBufferHandle` owns its entire decoded sample slab, and every scratch
buffer, delay line, reverb network, impulse response, stream ring and panner/resampler buffer
costs RAM too. `HrAudioBudget.hpp` bridges all Haruka PMR allocations to Euphemy's
`ResourceRegistry`/`ResidencyManager`:

- `AudioMemoryBudget` (`AudioAssetStreamer` alias) derives from `std::pmr::memory_resource` and
  wraps an optional backing `std::pmr::memory_resource*`. Every Haruka constructor that previously
  took `std::pmr::memory_resource* memRes` now takes `AudioMemoryBudget* budget = nullptr`; a
  non-null budget accounts every allocation in both `BudgetKind::CpuBytes` and
  `BudgetKind::AudioBytes` before delegating to its backing resource. Sharing one registry/residency
  with other asset kinds gives a combined CPU RAM ceiling plus an optional audio-specific ceiling.
- `AudioMemoryReservation` remains the explicit RAII lease API for callers reserving outside a PMR
  container; `makeSoundBuffer(..., AudioMemoryBudget*)` and every Haruka container allocate through
  the budget's PMR resource directly, so their memory returns automatically with the handle/object.
- `Mixer`, `Resampler`, `MatrixPanner`, `AmbisonicPanner`, sound effects (biquad/chorus/flanger/
  distortion/echo/reverb/equalizer/compressor/ring modulator/effect slots), `ImpulseResponse`,
  `Convolver` bookkeeping, spatial/HRTF renderers, streamers and sound buffers all forward the
  budget's resource to their PMR containers. Over-budget allocations throw `std::bad_alloc` (or
  return an invalid `SoundBufferHandle` from `makeSoundBuffer`).
- Reservations/allocations are refused when the requested bytes would exceed either ceiling;
  evictable entries are reclaimed through the shared `ResidencyManager` when it is over budget.
  Codec-internal raw allocations (for example inside libsndfile/openmpt/FFTConvolver internals)
  remain outside the PMR bridge.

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
  listener/source poses, distance curves, cones, Doppler, listener gain, source-relative
  offsets, cone-HF/air-absorption and room-rolloff controls; HRTF rendering is available
  through `HrtfRenderer` over a loaded `.mhr` dataset, while custom/GPU binaural DSP and
  ray-traced occlusion/reflections remain embedder-supplied through `BinauralRenderer` /
  `BinauralPanner` and `GeometricAcoustics` / `AudioScene::acousticOf()`. `AudioAccelerator`
  is the optional factory seam for a future GPU/out-of-tree backend; core Haruka stays
  CPU-only and has no Kaldi dependency. Ray tracing is still host-supplied: a solver
  returns direct gain/filter cutoffs, a reverb send, an optional reflection impulse
  response and optional fixed `AcousticPath` entries.

## TODOs and known gaps

- [ ] The runtime re-selection path is covered by contract/API tests; a real
      hot-unplug/daemon-restart integration test is not part of CI.
- [ ] `HrtfDataset`/`HrtfRenderer` load and validate `MinPHR02`/`MinPHR03` at the dataset's
      own rate; a mismatched stream rate is rejected rather than resampled. A future loader
      could resample offline if needed.
- [ ] GPU/Kaldi acceleration remains deferred to an optional out-of-tree module behind
      `AudioAccelerator` (study documented separately); no GPU code or Kaldi link is in Haruka.
- [ ] The effect catalogue is complete except the pitch shifter, the frequency shifter and the
      vocal morpher; each is optional and none is scheduled.
- [ ] `PortAudioDevice` reports no stream latency and exposes no buffer-count hint, so a host
      cannot read the device's reported latency to compensate its own scheduling.
- [ ] `GeometricAcoustics` returns one `AcousticResponse` per query with a fixed-size array of up
      to `maxAcousticPaths` (8) `AcousticPath` entries; multi-band frequency-dependent material
      responses or dynamically sized path lists are not modelled.
