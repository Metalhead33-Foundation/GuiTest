#ifndef EUPHWAVEMETADATA_HPP
#define EUPHWAVEMETADATA_HPP

/**
 * @file EuphWaveMetadata.hpp
 * @brief RIFF/WAVE loop and cue metadata parser (`smpl`, `cue `, `LIST`/`adtl`).
 *
 * Scans RIFF/WAVE containers for sustain/release sample loops (`smpl`), cue
 * markers (`cue `), and associated data list text (`LIST` of type `adtl`
 * carrying `labl`, `note`, and `ltxt` subchunks). Both byte-span and
 * `Elv::Io::Device` entry points are provided; the device overload skips audio
 * payloads via seeking and restores the caller's stream cursor.
 *
 * @section euph_wavemetadata_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | Streamed RIFF chunk reading | `Elv::Io::Device` | a raw `FILE*` or `std::ifstream` reader |
 * | Haruka loop-info API | `Hrk::parseWaveLoopInfo` delegates here | a second RIFF `smpl` scanner in Haruka |
 *
 * Layering note (docs/REUSE.md §3): `Euphemy` sits below `Haruka`, so keeping
 * the canonical RIFF parser here lets both `Euph::Media::Audio::SoundFile` and
 * `Hrk::parseWaveLoopInfo` share one implementation without inverting the
 * dependency edge.
 */

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include <Elvavena/Io/ElvIoDevice.hpp>
#include <Euphemy/Config/EuphLib.hpp>

namespace Euph {
namespace Media {
namespace Audio {

/**
 * @enum WaveLoopType
 * @brief Playback direction encoded by a RIFF `smpl` loop entry.
 */
enum class WaveLoopType : std::uint32_t {
	/** Play forward from startFrame to endFrame, then jump back to startFrame. */
	Forward = 0,
	/** Ping-pong forward and backward between startFrame and endFrame. */
	Alternating = 1,
	/** Play backward from endFrame to startFrame. */
	Backward = 2,
};

/**
 * @struct WaveSampleLoop
 * @brief One parsed sample loop entry from a RIFF `smpl` chunk.
 */
struct WaveSampleLoop {
	/** Matching cue point ID, if linked to a `cue ` marker. */
	std::uint32_t cuePointId = 0;
	/** Loop traversal direction. */
	WaveLoopType type = WaveLoopType::Forward;
	/** First frame included in the loop. */
	std::uint32_t startFrame = 0;
	/** Exclusive end frame (`rawInclusiveEnd + 1`). */
	std::uint32_t endFrame = 0;
	/** Fractional sample offset (0..2^32-1) from the `smpl` chunk. */
	std::uint32_t fraction = 0;
	/** Repeat count (`0` means loop indefinitely). */
	std::uint32_t playCount = 0;
};

/**
 * @struct WaveCuePoint
 * @brief One parsed marker from a RIFF `cue ` chunk, enriched by `LIST`/`adtl`.
 */
struct WaveCuePoint {
	/** Unique cue point identifier. */
	std::uint32_t id = 0;
	/** Play-order position in samples/frames. */
	std::uint32_t position = 0;
	/** Sample offset inside the referenced `data` chunk. */
	std::uint32_t sampleOffset = 0;
	/** Length in samples from an `adtl`/`ltxt` subchunk (0 if absent). */
	std::uint32_t sampleLength = 0;
	/** Label text from an `adtl`/`labl` subchunk (empty if absent). */
	std::string label;
	/** Note text from an `adtl`/`note` subchunk (empty if absent). */
	std::string note;
};

/**
 * @struct WaveMetadata
 * @brief Combined loop and cue metadata extracted from a RIFF/WAVE stream.
 */
struct WaveMetadata {
	/** Parsed sample loops from the `smpl` chunk (in file order). */
	std::vector<WaveSampleLoop> loops;
	/** Parsed cue points from `cue ` / `LIST`/`adtl` (in file order). */
	std::vector<WaveCuePoint> cues;
	/** MIDI unity note reported by the `smpl` chunk (0 if absent). */
	std::uint32_t midiUnityNote = 0;
	/** Duration of one sample in nanoseconds from the `smpl` chunk (0 if absent). */
	std::uint32_t samplePeriodNs = 0;
	/** True when a well-formed `smpl` chunk header was encountered. */
	bool hasSmpl = false;
	/** True when a well-formed `cue ` chunk header was encountered. */
	bool hasCue = false;
};

/**
 * @brief Parses RIFF/WAVE `smpl`, `cue `, and `LIST`/`adtl` metadata from bytes.
 * @param riff Whole RIFF/WAVE byte image (or header plus metadata chunks).
 * @return Populated WaveMetadata (empty/false flags on non-RIFF or truncated input).
 */
[[nodiscard]] MH_EUPH_API WaveMetadata parseWaveMetadata(std::span<const std::byte> riff);

/**
 * @brief Parses RIFF/WAVE `smpl`, `cue `, and `LIST`/`adtl` metadata from a seekable Device.
 *
 * Skips audio `data` and unrelated chunks by seeking rather than loading them
 * into memory, and restores the device cursor to its original offset before returning.
 *
 * @param device Readable, seekable byte device positioned anywhere in the stream.
 * @return Populated WaveMetadata (empty/false flags if invalid or unreadable).
 */
[[nodiscard]] MH_EUPH_API WaveMetadata parseWaveMetadata(Elv::Io::Device& device);

} // namespace Audio
} // namespace Media
} // namespace Euph

#endif // EUPHWAVEMETADATA_HPP
