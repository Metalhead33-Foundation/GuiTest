#ifndef HRKWAVEMETADATA_HPP
#define HRKWAVEMETADATA_HPP
/**
 * @file HrkWaveMetadata.hpp
 * @brief RIFF WAV loop metadata: scans the `smpl` chunk and wraps sample positions.
 *
 * The `smpl` chunk carries the sample's sustain loop (`start`, inclusive `end`, `playCount`);
 * `parseWaveLoopInfo` reads the first loop from a whole RIFF file and `waveFrameAfterLoop`
 * maps a frame position past the loop end back into `[loopStart, loopEnd)`.
 */
#include <Haruka/HarukaLib.hpp>
#include <cstddef>
#include <cstdint>
#include <span>

namespace Hrk {

/** @brief One sample loop from a WAV `smpl` chunk, in frames. */
struct WaveLoopInfo {
bool valid = false;       ///< True when a usable loop was found.
std::uint32_t loopStart = 0; ///< First frame of the loop.
std::uint32_t loopEnd = 0;   ///< First frame after the loop (the chunk's inclusive end + 1).
	std::uint32_t loopCount = 0; ///< `smpl` playCount; 0 means loop forever.
};

/**
 * @brief Parses the first sample loop from a RIFF/WAVE byte image.
 * @param riff Whole file bytes (or at least the RIFF header and chunks).
 * @return The loop; `valid` is false for a non-RIFF stream, a missing/short `smpl` chunk, zero
 *         loops or a loop whose end precedes its start.
 */
[[nodiscard]] MH_HARUKA_API WaveLoopInfo parseWaveLoopInfo(std::span<const std::byte> riff) noexcept;

/**
 * @brief Maps a frame position past the loop end back into `[loopStart, loopEnd)`.
 * @param loop Loop metadata.
 * @param frame Current frame position.
 * @param frameCount Total frames in the buffer; bounds @ref WaveLoopInfo::loopEnd when smaller.
 * @return @p frame when the loop is invalid or does not start; otherwise the wrapped position.
 */
[[nodiscard]] MH_HARUKA_API std::uint64_t waveFrameAfterLoop(const WaveLoopInfo& loop,
		std::uint64_t frame, std::uint64_t frameCount) noexcept;

} // namespace Hrk
#endif // HRKWAVEMETADATA_HPP
