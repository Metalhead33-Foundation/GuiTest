\page mod_voiceanalyser VoiceAnalyser

# VoiceAnalyser

*The voice line to `.lvis` viseme track tool of [`docs/ASSET_PIPELINE.md`](../../docs/ASSET_PIPELINE.md) §2.4*

The lip-sync pipeline's first stage: a recorded voice line becomes a
[`VisemeTrack`](../../Lib/Lotte/Asset/LteVisemeFormat.hpp) - a timed list of viseme names and
amounts - written as a canonical `.lvis` record. A face's
[`.lvmap`](../../Lib/Lotte/Asset/LteVisemeMap.hpp) then turns that track into an ordinary
`ClipRecord` whose `Weights` track the existing morph sampler already plays
(`expandVisemeTrack`, no new sampler).

**Status: implemented (both paths).**

| Mode | What it reads | Vocabulary |
|---|---|---|
| `spectral` (default) | the **formants**: Hann-windowed FFT per 40 ms key (`Elv::Util::fft1D`), spectrum smoothed over 150 Hz, each frame's envelope divided by the clip's long-term average (that removes the voice's fixed tilt, with a floor at 2 % of the average's mean), the log-ratio smoothed over 75 Hz, and two peaks picked - `F1` in 250..1000 Hz, `F2` above it to 2800 Hz | `sil`, `M`, `AA`, `E`, `O`, `U` |
| `amplitude` | the **envelope**: RMS per 40 ms window against the clip's peak, with an attack/release smoother | `sil`, `M`, `AA` |

Both paths share the key grid (one key per 40 ms, centred on its hop), the gate (`floor`
silent, `floor..closedBand` the closed viseme `M`) and the smoothing weights, so the two can be
compared key for key. The level is measured in the voice band only (350..5000 Hz), so a
bass-heavy music bed under a pause does not open the mouth the way it does in the amplitude
path. The vowel chart thresholds are documented in `VoiceAnalysis.hpp`: `F1 >= 580` is `AA`,
`F1 >= 470` is `E` when `F2 >= 1700` else `O`, `F1 >= 370` is `E` when `F2 >= 1500` else `O`,
otherwise `E` when `F2 >= 1500` else `U`. `F1` leads because it is the jaw; a vowel replaces the
held one only after two consecutive frames, and a closure keeps the held vowel for five frames.

Still not a phoneme recogniser: it reads two formant frequencies, so `I` lands in `E`, `U` is
rare, and a consonant closure is the level dipping rather than a stop. Speech-synthesis or
forced-alignment timings would write the same `.lvis` record with exact visemes.

## 1. Commands

```text
VoiceAnalyser <voice> <out.lvis> [--name <track>] [--mode spectral|amplitude]
              [--window <ms>] [--floor <0..1>] [--closed <0..1>]
VoiceAnalyser --version
```

| Option | Meaning |
|---|---|
| `--name <track>` | The track's identity; the default is the voice file's stem |
| `--mode <m>` | `spectral` (default) or `amplitude` |
| `--window <ms>` | RMS window, and the spacing of the keys (default 40) |
| `--floor <0..1>` | Normalised level below which the mouth is closed (default 0.10) |
| `--closed <0..1>` | Normalised level below which the viseme is `M` rather than `AA` (default 0.40) |

It prints the mode, the key count, the duration and the per-viseme key counts, and exits
non-zero on the first failure - the same contract
[`ShaderGen`](../ShaderGen/README.md) and [`AssetConverter`](../AssetConverter/README.md) follow,
so a build rule can call it.

## 2. What it reads

Anything libsndfile decodes (`MP3`, `WAV`, `OGG`, `FLAC`), through
`Euph::Media::Audio::SoundFile`; channels are averaged to mono and the track's `audioAsset`
records the file's name so the game can pair the sound with the face. The record never carries
samples.

## 3. What is lossy, and what is reported

- **Phonemes**: neither path classifies phones. The amplitude path sees loudness only; the
  spectral path reads `F1`/`F2` peaks and folds six visemes out of them - a plausible mouth,
  not a transcript.
- **A music bed**: the spectral level is the voice band (350..5000 Hz), so a bass-only bed is
  gated; music with energy in the formant range is still read as voice.
- **Provenance**: source text, phoneme timings and the analyser version are not in `.lvis`
  ([`docs/BINARY_FORMATS.md`](../../docs/BINARY_FORMATS.md) §6 forbids time-dependent fields).
- **`audioAsset`**: the file name as given; keeping it resolvable is the caller's job.

## 4. Build and licence

The tool links `Lib/Lotte` for the record types (`writeVisemeTrack`) and `Lib/Euphemy` for the
decode - the permitted case of the licence policy in
[`docs/ASSET_PIPELINE.md`](../../docs/ASSET_PIPELINE.md) §3.2. `Project.pro` builds it
(`VoiceAnalyser.subdir = Tools/VoiceAnalyser`, `VoiceAnalyser.depends = Lotte Euphemy`).

## 5. TODO

- **Speech timings**: a speech synthesiser or forced alignment writing the same `.lvis`
  record with exact visemes.
- **Text or phoneme timings**: a third input to the same `.lvis` record.
- **The `.lvmap` and expansion stages** for the tool side: the records exist and
  `Lotte::Asset::parseVisemeMap` / `expandVisemeTrack` implement them; a converter stage that
  writes the expanded clip next to the track waits on the Sandbox demo.
