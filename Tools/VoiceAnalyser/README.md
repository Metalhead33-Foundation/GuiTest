\page mod_voiceanalyser VoiceAnalyser

# VoiceAnalyser

*The voice line to `.lvis` viseme track tool of [`docs/ASSET_PIPELINE.md`](../../docs/ASSET_PIPELINE.md) §2.4*

The lip-sync pipeline's first stage: a recorded voice line becomes a
[`VisemeTrack`](../../Lib/Lotte/Asset/LteVisemeFormat.hpp) - a timed list of viseme names and
amounts - written as a canonical `.lvis` record. A face's
[`.lvmap`](../../Lib/Lotte/Asset/LteVisemeMap.hpp) then turns that track into an ordinary
`ClipRecord` whose `Weights` track the existing morph sampler already plays
(`expandVisemeTrack`, no new sampler).

**Status: implemented (four paths: `spectral`, `lpc`, `amplitude`, `rhubarb`).**

| Mode | What it reads | Vocabulary |
|---|---|---|
| `spectral` (default) | the **formants**, from an FFT envelope: Hann-windowed FFT per 40 ms key (`Elv::Util::fft1D`), spectrum smoothed over 150 Hz, each frame's envelope divided by the clip's long-term average (that removes the voice's fixed tilt, with a floor at 2 % of the average's mean), the log-ratio smoothed over 75 Hz, and two peaks picked - `F1` in 250..1000 Hz, `F2` above it to 2800 Hz | `sil`, `M`, `AA`, `E`, `O`, `U` |
| `lpc` | the **formants**, from an all-pole model of the vocal tract: resample to twice the ceiling (10 kHz at the default 5000 Hz), +6 dB/oct pre-emphasis from 50 Hz, a Gaussian 25 ms frame, autocorrelation + Levinson-Durbin of order `2 x 7`, and `F1`/`F2` as the first two local maxima of `1 / abs(A)^2` | `sil`, `M`, `AA`, `E`, `O`, `U` |
| `amplitude` | the **envelope**: RMS per 40 ms window against the clip's peak, with an attack/release smoother | `sil`, `M`, `AA` |
| `rhubarb` | **Rhubarb Lip Sync's** mouth cues, run as an external tool (or `--rhubarb-json` an export it already wrote) and resampled onto the key grid (§2) | `A`..`H`, `X` |

The three in-tree paths share the key grid (one key per 40 ms, centred on its hop), the gate
(`floor` silent, `floor..closedBand` the closed viseme `M`) and the smoothing weights, so they
can be compared key for key. The level is measured in the voice band only (350..5000 Hz), so a
bass-heavy music bed under a pause does not open the mouth the way it does in the amplitude
path. The vowel chart thresholds are documented in `VoiceAnalysis.hpp`: `F1 >= 580` is `AA`,
`F1 >= 470` is `E` when `F2 >= 1700` else `O`, `F1 >= 370` is `E` when `F2 >= 1500` else `O`,
otherwise `E` when `F2 >= 1500` else `U`. `F1` leads because it is the jaw; a vowel replaces the
held one only after two consecutive frames, and a closure keeps the held vowel for five frames.

The `lpc` path reads the same chart off a *resonance* rather than off a peak of a
long-term-normalised spectrum, and the two readings are not the same number: on the Dorn line
the spectral path's `F1` sits around 670 Hz (median) where the LPC one sits around 480 Hz -
which is the average male vowel's true `F1`. The same chart therefore puts more keys in `O`
and fewer in `AA` there (`spectral`: `AA 749 E 625 O 131 U 129`; `lpc`: `AA 457 E 302 O 754
U 119`, with the same `sil 272 M 565`). A frame whose envelope has no local maximum in
250..1000 Hz has no `F1` to read at all and keeps the held vowel instead of guessing.

Still not a phoneme recogniser: `spectral` and `lpc` read two formant frequencies, so `I`
lands in `E`, `U` is rare, and a consonant closure is the level dipping rather than a stop -
`rhubarb` is the path that has real consonant shapes. Speech-synthesis or forced-alignment
timings would write the same `.lvis` record with exact visemes.

## 1. Commands

```text
VoiceAnalyser <voice> <out.lvis> [--name <track>]
              [--mode spectral|lpc|amplitude|rhubarb]
              [--window <ms>] [--floor <0..1>] [--closed <0..1>]
              [--lpc-ceiling <hz>] [--rhubarb <exe>] [--rhubarb-json <file>]
              [--dialog <txt>]
VoiceAnalyser --version
```

| Option | Meaning |
|---|---|
| `--name <track>` | The track's identity; the default is the voice file's stem |
| `--mode <m>` | `spectral` (default), `lpc`, `amplitude` or `rhubarb` |
| `--window <ms>` | RMS window, and the spacing of the keys (default 40) |
| `--floor <0..1>` | Normalised level below which the mouth is closed (default 0.10) |
| `--closed <0..1>` | Normalised level below which the viseme is `M` rather than `AA` (default 0.40) |
| `--lpc-ceiling <hz>` | LPC formant ceiling; the analysis resamples to twice it (default 5000 - a male voice, 5500 for a female one) |
| `--rhubarb <exe>` | The `rhubarb` binary for `--mode rhubarb` (default `rhubarb`, i.e. looked up on `PATH`) |
| `--rhubarb-json <file>` | Read an export rhubarb already wrote instead of running it |
| `--dialog <txt>` | The line's words for `--mode rhubarb`, passed to rhubarb as `-d` |

It prints the mode, the key count, the duration and the per-viseme key counts, and exits
non-zero on the first failure - the same contract
[`ShaderGen`](../ShaderGen/README.md) and [`AssetConverter`](../AssetConverter/README.md) follow,
so a build rule can call it.

## 2. Rhubarb Lip Sync (`--mode rhubarb`)

[Rhubarb Lip Sync](https://github.com/DanielSWolf/rhubarb-lip-sync) is the external analyser of
`--mode rhubarb`: it recognises *phones*, so it has the consonant shapes a formant reader only
ever sees as a dip in the level. It is an external binary on the tool side of
[`docs/ASSET_PIPELINE.md`](../../docs/ASSET_PIPELINE.md) §3.2 - a subprocess, never linked, and
optional: the other three modes need nothing outside this tree.

**It is vendored.** `extern/rhubarb-lip-sync` is a git submodule (MIT; its PocketSphinx,
sphinxbase and flite come bundled in its own tree, so no system speech library is needed).
Build it out-of-tree the way the other `extern/` projects are built, then point `--rhubarb` at
it:

```sh
git submodule update --init extern/rhubarb-lip-sync
cmake -S extern/rhubarb-lip-sync/rhubarb -B build/rhubarb -DCMAKE_BUILD_TYPE=Release
make -C build/rhubarb -j16 rhubarb
VoiceAnalyser line.wav line.lvis --mode rhubarb --rhubarb build/rhubarb/rhubarb
```

Nothing is written into the source tree: the binary lands in `build/rhubarb/rhubarb` with its
`res/sphinx` (the en-us PocketSphinx model) copied beside it. With `rhubarb` on `PATH` the
`--rhubarb` option can be left out. Built and run with Rhubarb 1.14.0: the Dorn line came out
as `A 190 B 969 C 419 D 89 E 238 F 201 G 46 H 77 X 242` over 2471 keys.

Rhubarb reads WAVE only and is launched as

```text
rhubarb -q -f json --threads 1 -o <temp.json> <temp.wav>
```

`--threads 1` is deliberate: rhubarb's default is a worker per core, and two runs on the same
99 s line differed (32 s on every core, 105 s on one). A canonical `.lvis` has to be
reproducible, so the tool pays the time for a byte-identical record.

so `VoiceAnalyser` first writes the decoded line (any format libsndfile reads) as a 16-bit mono
WAVE through `writeWav`, and deletes it after the run. `--rhubarb-json <file>` skips the run
and reads an export that already exists - the way to test the translation without the tool.
Rhubarb's JSON is a `metadata` block (`soundFile`, `duration`) and a `mouthCues` array of
`{ "start", "end", "value" }`, with `value` a shape letter (`A`..`H`) or `X` for the rest pose:

```json
{ "start": 0.20, "end": 0.44, "value": "D" }
```

A cue is a variable-length syllable, and the pipeline wants the fixed key grid
(`expandVisemeTrack` writes one weight vector per key), so `analyseRhubarbCues` samples the
cues at the key times: the viseme is the shape held at the key's time, a key outside every cue
is `X`, and the track's vocabulary is `A`..`H`, `X`.

A key's **amount** is not flat. Rhubarb's cues are held 2D cel poses - full strength from a
cue's first frame to its last, then a cut - so the amount is scaled by the same
`attack`/`release`-smoothed voice-band level the formant paths use:
`0.55 + 0.45 * sqrt(level)`, 0 for `X`. A consonant between two vowels then dips instead of
popping at 100 %, and the jaw rides the syllables, while a normal speaking volume stays near
full strength - a lower base and a linear level read as mumbling. (`expandVisemeTrack` adds
the other half of that: the expanded weights get a `[0.15, 0.70, 0.15]` shoulder in the keys
beside each shape, zero outside the clip, and the shoulder never lowers a key - a one-key
vowel keeps its full height and a lip closure is touched by 15 % of its neighbours. That
applies to every track, spectral and LPC included.) With no audio
to follow - `analyseRhubarbCues` called with no samples - the amount is 1.

`--dialog <file>` passes the line's words to rhubarb as `-d`: PocketSphinx knows its dictionary
and language model either way, but the words themselves put far fewer frames in rhubarb's
catch-all shape.

A face's `.lvmap` binds those names like any other viseme. For the male head the shapes map
onto the rig's targets about like this (Rhubarb's phonetic notes in brackets):

| Shape | Rhubarb's meaning | Suggested `.lvmap` binding |
|---|---|---|
| `A` | closed lips (`P`, `B`, `M`) | `mouthShrugLower 0.35`, `mouthRollLower 0.2` - this rig's closed viseme `M` |
| `B` | teeth close together, barely open (most consonants) | `jawOpen 0.14`, `mouthStretchLeft/Right 0.06` |
| `C` | open, slightly rounded (`E`, `EH`) | the `E` binding |
| `D` | wide open (`AA`, `AE`, `AH`) | the `AA` binding |
| `E` | rounded, medium open (`AO`, `ER`, `OW`) | the `O` binding |
| `F` | puckered (`UW`, `W`, `OW`) | the `U` binding |
| `G` | upper teeth on lower lip (`F`, `V`) | `jawOpen 0.1`, `mouthUpperUpLeft/Right 0.1` |
| `H` | tongue to the roof of the mouth (`L`) | `jawOpen 0.3` |
| `X` | rest, not speaking | empty (the rest pose) |

The male head's converted directory carries `head_rhubarb.lvmap` and `teeth_rhubarb.lvmap` that
follow this table, and the **MetaHuman Lip-Sync Demo's clips are the Rhubarb ones**:
`dorn_line_rhubarb.lvis` expanded through those maps into `dorn_head_lip.lanim` /
`dorn_teeth_lip.lanim`. The six-viseme spectral track (`dorn_line.lvis`) and its maps
(`head.lvmap`, `teeth.lvmap`) stay beside them, and either pair expands into the same clip
names.

## 3. What it reads

Anything libsndfile decodes (`MP3`, `WAV`, `OGG`, `FLAC`), through
`Euph::Media::Audio::SoundFile`; channels are averaged to mono and the track's `audioAsset`
records the file's name so the game can pair the sound with the face. The record never carries
samples.

## 4. What is lossy, and what is reported

- **Phonemes**: `spectral` and `lpc` do not classify phones - `lpc` reads `F1`/`F2` resonances
  and folds six visemes out of them, a plausible mouth and not a transcript; `amplitude` sees
  loudness only; `rhubarb` is the one that recognises phones, through its own PocketSphinx
  model (a dialog text file sharpens it).
- **A music bed**: the level is the voice band (350..5000 Hz), so a bass-only bed is gated;
  music with energy in the formant range is still read as voice. `rhubarb` makes no such
  attempt - it expects the voice recording.
- **Provenance**: source text, phoneme timings and the analyser version are not in `.lvis`
  ([`docs/BINARY_FORMATS.md`](../../docs/BINARY_FORMATS.md) §6 forbids time-dependent fields).
- **`audioAsset`**: the file name as given; keeping it resolvable is the caller's job.

## 5. Build and licence

The tool links `Lib/Lotte` for the record types (`writeVisemeTrack`) and `Lib/Euphemy` for the
decode - the permitted case of the licence policy in
[`docs/ASSET_PIPELINE.md`](../../docs/ASSET_PIPELINE.md) §3.2 - and `nlohmann_json` for
rhubarb's export. `Project.pro` builds it (`VoiceAnalyser.subdir = Tools/VoiceAnalyser`,
`VoiceAnalyser.depends = Lotte Euphemy`). Rhubarb is vendored as the submodule
`extern/rhubarb-lip-sync` (MIT) and built out-of-tree under `build/rhubarb`, never linked into
an engine library - the same boundary as `extern/FontPacker` (§3.2).

## 6. TODO

- **Speech timings**: a speech synthesiser or forced alignment writing the same `.lvis`
  record with exact visemes; text or phoneme timings are the third input to that record.
- **A chart per voice**: the six-viseme thresholds are one male-voiced chart, and the `lpc`
  path's `F1` sits ~200 Hz below the spectral path's on the same line; a `--chart` (or a
  ceiling-scaled chart for a female or child voice) is the follow-on.
- **Idle tracks**: the rig's blinks and eye look are `Weights` targets in the same `.lmorph`
  but no viseme drives them; an idle blink is a track, not a viseme (see `Sandbox/README.md`).
