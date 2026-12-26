#ifndef EUPHWEBMSTREAM_HPP
#define EUPHWEBMSTREAM_HPP
/**
 * @file EuphWebmStream.hpp
 * @brief Royalty-free WebM/EBML streaming video demuxer and VP8/VP9 + Opus decoder.
 *
 * Streams cutscenes, animated menus and in-world displays from any `Elv::Io::Device` without
 * buffering the whole file:
 *
 * - `WebmDemuxer` parses EBML headers (`Info`, `Tracks`) and incrementally yields `WebmPacket`
 *   entries from `Cluster` `SimpleBlock` / `BlockGroup` frames with `rewind()` for loops.
 * - `VideoStreamDecoder` wraps `libvpx` (`VP8`/`VP9`) and `libopus` (`Opus`) behind
 *   `MH_EUPH_HAS_WEBM_CODECS`, emitting planar I420 `VideoFrame`s (ready for YUV texture upload or
 *   `toRgba8()` conversion into `Image::DecodeTarget`) and float PCM `AudioPcmPacket`s (ready for
 *   Haruka audio streamers).
 * - `VideoSyncClock` decides `Wait` / `Present` / `Drop` against the audio playback clock.
 * - `writeWebmStream()` emits a conformant WebM/EBML container (used by offline tools and tests).
 *
 * @section euph_webm_stream_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | streaming byte source/sink | `Elv::Io::Device` (`ElvIoDevice.hpp`) | a file-path-only reader |
 * | big/little endian scalar I/O | `Elv::Io::DataStream<Elv::Util::Endian::Big|Little>` | hand-rolled byte codecs |
 * | RGBA frame output | `Image::DecodeTarget`, `Image::Format::RGBA8U` | a second image container |
 * | royalty-free codecs | system `libvpx` (`VP8`/`VP9`) and `libopus` (`Opus`) | a vendored codec |
 */
#include <Euphemy/Config/EuphLib.hpp>
#include <Euphemy/Media/Image/EuphImageDecodeTarget.hpp>
#include <Elvavena/Io/ElvIoDevice.hpp>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <span>
#include <string>
#include <vector>

namespace Euph {
namespace Media {
namespace Video {

/** @brief Video codec stored in a WebM track. */
enum class VideoCodec : std::uint8_t {
	Unknown = 0, ///< Unsupported or absent video track.
	Vp8,         ///< `V_VP8` (libvpx).
	Vp9          ///< `V_VP9` (libvpx).
};

/** @brief Audio codec stored in a WebM track. */
enum class AudioCodec : std::uint8_t {
	Unknown = 0, ///< Unsupported or absent audio track.
	Opus         ///< `A_OPUS` (libopus).
};

/** @brief Track and timing metadata parsed from a WebM Segment. */
struct WebmStreamInfo {
	/// @brief Segment TimestampScale in nanoseconds per tick (WebM default: 1 ms).
	std::uint64_t timestampScaleNs = 1000000ull;
	/// @brief Optional stream duration in seconds (`0` if unspecified).
	double durationSeconds = 0.0;
	/// @brief Track number for the selected video track (`0` = none).
	std::uint64_t videoTrackNumber = 0;
	/// @brief Video codec for @ref videoTrackNumber.
	VideoCodec videoCodec = VideoCodec::Unknown;
	/// @brief Encoded video width in pixels.
	std::uint32_t width = 0;
	/// @brief Encoded video height in pixels.
	std::uint32_t height = 0;
	/// @brief Track number for the selected audio track (`0` = none).
	std::uint64_t audioTrackNumber = 0;
	/// @brief Audio codec for @ref audioTrackNumber.
	AudioCodec audioCodec = AudioCodec::Unknown;
	/// @brief Audio sample rate in Hz (Opus always decodes at 48 kHz by default).
	std::uint32_t audioSampleRate = 48000;
	/// @brief Audio channel count.
	std::uint32_t audioChannels = 0;
	/// @brief OpusHead pre-skip sample count to trim from the start of the decoded stream.
	std::uint16_t opusPreSkip = 0;
	/// @brief Optional raw `CodecPrivate` bytes (for example `OpusHead`).
	std::vector<std::byte> audioCodecPrivate;
};

/** @brief One demuxed compressed video or audio frame. */
struct WebmPacket {
	/// @brief Track number this packet belongs to.
	std::uint64_t trackNumber = 0;
	/// @brief Presentation timestamp in seconds.
	double ptsSeconds = 0.0;
	/// @brief True when marked as a keyframe (`SimpleBlock` flag `0x80`).
	bool keyframe = false;
	/// @brief Compressed frame bytes.
	std::vector<std::byte> payload;
};

/** @brief Decoded planar I420 (YUV420P) video frame. */
struct MH_EUPH_API VideoFrame {
	std::uint32_t width = 0;             ///< Visible frame width in pixels.
	std::uint32_t height = 0;            ///< Visible frame height in pixels.
	double ptsSeconds = 0.0;             ///< Presentation timestamp in seconds.
	std::uint32_t yStride = 0;           ///< Bytes per row in @ref yPlane.
	std::uint32_t uvStride = 0;          ///< Bytes per row in @ref uPlane / @ref vPlane.
	std::vector<std::uint8_t> yPlane;    ///< Luma plane (`yStride * height`).
	std::vector<std::uint8_t> uPlane;    ///< Chroma U plane (`uvStride * ((height + 1) / 2)`).
	std::vector<std::uint8_t> vPlane;    ///< Chroma V plane (`uvStride * ((height + 1) / 2)`).

	/** @brief True when extents and plane sizes are consistent. */
	[[nodiscard]] bool valid() const noexcept;
	/** @brief Converts this I420 frame into an `RGBA8U` frame appended to @p target. */
	void toRgba8(Euph::Media::Image::DecodeTarget& target) const;
};

/** @brief Decoded interleaved float PCM audio packet ready for Haruka streamers. */
struct AudioPcmPacket {
	double ptsSeconds = 0.0;               ///< Presentation timestamp in seconds.
	std::uint32_t sampleRate = 48000;      ///< Output sample rate in Hz.
	std::uint32_t channels = 0;            ///< Interleaved channel count.
	std::vector<float> interleavedSamples; ///< Interleaved samples in `[-1, 1]`.
};

/** @brief Result of one @ref VideoStreamDecoder::step call. */
enum class VideoStepStatus : std::uint8_t {
	VideoFrameReady,  ///< A decoded video frame is queued for @ref VideoStreamDecoder::takeVideoFrame.
	AudioPacketReady, ///< A decoded PCM packet is queued for @ref VideoStreamDecoder::takeAudioPacket.
	EndOfStream,      ///< End of container reached.
	NeedMorePackets,  ///< Packet consumed; call @ref VideoStreamDecoder::step again.
	Error             ///< Demux or codec failure.
};

/** @brief Incremental EBML/WebM demuxer reading directly from an `Elv::Io::Device`. */
class MH_EUPH_API WebmDemuxer {
public:
	/** @brief Opens @p device (borrowed; must outlive the demuxer) and parses headers. */
	bool open(Elv::Io::Device& device, std::string* errorOut = nullptr);
	/** @brief Detaches from the underlying device and resets state. */
	void close() noexcept;
	/** @brief True once headers were parsed successfully. */
	[[nodiscard]] bool isOpen() const noexcept { return device_ != nullptr; }
	/** @brief Stream metadata parsed from `Info` and `Tracks`. */
	[[nodiscard]] const WebmStreamInfo& info() const noexcept { return info_; }
	/** @brief Seeks back to the first `Cluster` for looping playback. */
	bool rewind(std::string* errorOut = nullptr);
	/**
	 * @brief Reads the next compressed packet from the stream.
	 * @param out Receives the packet on success.
	 * @param eof Set true when end of stream is reached cleanly.
	 * @param errorOut Optional error message sink.
	 * @return True when a packet was read or clean EOF was reached; false on error.
	 */
	bool readNextPacket(WebmPacket& out, bool& eof, std::string* errorOut = nullptr);

private:
	Elv::Io::Device* device_ = nullptr;
	WebmStreamInfo info_ {};
	std::size_t segmentDataEnd_ = 0;
	std::size_t firstClusterOffset_ = 0;
	std::size_t clusterEnd_ = 0;
	std::uint64_t currentClusterTime_ = 0;
	bool inCluster_ = false;
};

/**
 * @brief Writes a minimal conformant WebM/EBML stream containing @p info and @p packets.
 */
[[nodiscard]] MH_EUPH_API bool writeWebmStream(Elv::Io::Device& device,
		const WebmStreamInfo& info, std::span<const WebmPacket> packets,
		std::string* errorOut = nullptr);

/** @brief Streaming VP8/VP9 + Opus decoder built over @ref WebmDemuxer. */
class MH_EUPH_API VideoStreamDecoder {
public:
	VideoStreamDecoder();
	~VideoStreamDecoder();
	VideoStreamDecoder(const VideoStreamDecoder&) = delete;
	VideoStreamDecoder& operator=(const VideoStreamDecoder&) = delete;
	VideoStreamDecoder(VideoStreamDecoder&&) noexcept;
	VideoStreamDecoder& operator=(VideoStreamDecoder&&) noexcept;

	/** @brief True when built with `libvpx` and `libopus` support (`MH_EUPH_HAS_WEBM_CODECS`). */
	[[nodiscard]] static bool codecsAvailable() noexcept;

	/** @brief Opens @p device (borrowed) and initializes decoders for detected tracks. */
	bool open(Elv::Io::Device& device, std::string* errorOut = nullptr);
	/** @brief Releases decoder handles and detaches from the device. */
	void close() noexcept;
	/** @brief Rewinds to the start of the first cluster and resets decoder state. */
	bool rewind(std::string* errorOut = nullptr);
	/** @brief Parsed track metadata. */
	[[nodiscard]] const WebmStreamInfo& info() const noexcept { return demuxer_.info(); }
	/** @brief Advances the stream by demuxing and decoding one packet. */
	VideoStepStatus step(std::string* errorOut = nullptr);
	/** @brief Pops the oldest decoded video frame if available. */
	bool takeVideoFrame(VideoFrame& out);
	/** @brief Pops the oldest decoded PCM audio packet if available. */
	bool takeAudioPacket(AudioPcmPacket& out);

private:
	void destroyCodecs() noexcept;
	bool initCodecs(std::string* errorOut);

	WebmDemuxer demuxer_;
	void* vpxDecoder_ = nullptr;
	void* opusDecoder_ = nullptr;
	bool vpxInitialized_ = false;
	std::uint32_t preSkipRemaining_ = 0;
	std::deque<VideoFrame> videoQueue_;
	std::deque<AudioPcmPacket> audioQueue_;
};

/** @brief Audio-master clock policy deciding whether to wait for, present, or drop a video frame. */
struct VideoSyncClock {
	/// @brief Lead window in seconds within which a slightly early frame presents immediately.
	double leadToleranceSeconds = 0.015;
	/// @brief Lateness threshold beyond which a frame should be dropped to catch up.
	double dropLateThresholdSeconds = 0.100;

	/** @brief Presentation decision for one video frame timestamp. */
	enum class Action : std::uint8_t {
		Wait,    ///< Frame is too early; keep waiting.
		Present, ///< Present the frame now.
		Drop     ///< Frame is too late; skip presentation.
	};

	/** @brief Compares @p framePtsSeconds against @p audioClockSeconds. */
	[[nodiscard]] Action evaluate(double framePtsSeconds, double audioClockSeconds) const noexcept
	{
		const double delta = framePtsSeconds - audioClockSeconds;
		if (delta > leadToleranceSeconds)
			return Action::Wait;
		if (delta < -dropLateThresholdSeconds)
			return Action::Drop;
		return Action::Present;
	}
};

} // namespace Video
} // namespace Media
} // namespace Euph

#endif // EUPHWEBMSTREAM_HPP
