\page mod_voiceanalyser VoiceAnalyser

# VoiceAnalyser

*The voice line to `.lvis` viseme track tool of [`docs/ASSET_PIPELINE.md`](../../docs/ASSET_PIPELINE.md) §2.4*

The lip-sync pipeline's first stage: a recorded voice line becomes a
[`VisemeTrack`](../../Lib/Lotte/Asset/LteVisemeFormat.hpp) - a timed list of viseme names and
amounts - written as a canonical `.lvis` record. A face's
[`.lvmap`](../../Lib/Lotte/Asset/LteVisemeMap.hpp) then turns that track into an ordinary
`ClipRecord` whose `Weights` track the existing morph sampler already plays
(`expandVisemeTrack`, no new sampler).

**Status: implemented (amplitude path).** It moves the mouth with the voice's envelope - RMS per
40 ms window, normalised against the clip's own peak, three bands (`sil`, `M`, `AA`) with an
attack/release smoother. That is enough to see a head talk in time and it needs no FFT. It does
not classify phonemes and cannot tell vowels apart; the spectral path and speech-synthesis
timings of §2.4 write the same record later.

## 1. Commands

```text
VoiceAnalyser <voice> <out.lvis> [--name <track>] [--window <ms>] [--floor <0..1>] [--closed <0..1>]
VoiceAnalyser --version
```

| Option | Meaning |
|---|---|
| `--name <track>` | The track's identity; the default is the voice file's stem |
| `--window <ms>` | RMS window, and the spacing of the keys (default 40) |
| `--floor <0..1>` | Normalised level below which the mouth is closed (default 0.10) |
| `--closed <0..1>` | Normalised level below which the viseme is `M` rather than `AA` (default 0.40) |

The tool prints what it wrote and exits non-zero on the first failure - the same contract
[`ShaderGen`](../ShaderGen/README.md) and [`AssetConverter`](../AssetConverter/README.md) follow,
so a build rule can call it.

## 2. What it reads

Anything libsndfile decodes (`MP3`, `WAV`, `OGG`, `FLAC`), through
`Euph::Media::Audio::SoundFile`; channels are averaged to mono and the track's `audioAsset`
records the file's name so the game can pair the sound with the face. The record never carries
samples.

## 3. What is lossy, and what is reported

- **Phonemes**: the amplitude path sees loudness, not articulation. A loud window is `AA`, a
  quiet one `M`, nothing below the floor - a plausible mouth, not a correct one.
- **Provenance**: source text, phoneme timings and the analyser version are not in `.lvis`
  ([`docs/BINARY_FORMATS.md`](../../docs/BINARY_FORMATS.md) §6 forbids time-dependent fields).
- **`audioAsset`**: the file name as given; keeping it resolvable is the caller's job.

## 4. Build and licence

The tool links `Lib/Lotte` for the record types (`writeVisemeTrack`) and `Lib/Euphemy` for the
decode - the permitted case of the licence policy in
[`docs/ASSET_PIPELINE.md`](../../docs/ASSET_PIPELINE.md) §3.2. `Project.pro` builds it
(`VoiceAnalyser.subdir = Tools/VoiceAnalyser`, `VoiceAnalyser.depends = Lotte Euphemy`).

## 5. TODO

- **The spectral path**: `Elv::Util::fft1D` per frame and a band classification into phonemes
  collapsed to visemes (§2.4).
- **Text or phoneme timings**: a third input to the same `.lvis` record.
- **The `.lvmap` and expansion stages** for the tool side: the records exist and
  `Lotte::Asset::parseVisemeMap` / `expandVisemeTrack` implement them; a converter stage that
  writes the expanded clip next to the track waits on the Sandbox demo.
