#include <Euphemy/Media/Video/EuphWebmStream.hpp>
#include <Elvavena/Io/ElvDataStream.hpp>
#include <Euphemy/Io/EuphConstBufferDevice.hpp>
#include <Euphemy/Io/EuphMemoryDevice.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>

#ifdef MH_EUPH_HAS_WEBM_CODECS
#include <opus/opus.h>
#include <vpx/vp8dx.h>
#include <vpx/vpx_decoder.h>
#endif

namespace Euph {
namespace Media {
namespace Video {

namespace {

using BigStream = Elv::Io::DataStream<Elv::Util::Endian::Big>;
using LittleStream = Elv::Io::DataStream<Elv::Util::Endian::Little>;

// EBML / Matroska / WebM element IDs.
constexpr std::uint64_t kIdEbml = 0x1A45DFA3ull;
constexpr std::uint64_t kIdDocType = 0x4282ull;
constexpr std::uint64_t kIdSegment = 0x18538067ull;
constexpr std::uint64_t kIdInfo = 0x1549A966ull;
constexpr std::uint64_t kIdTimestampScale = 0x2AD7B1ull;
constexpr std::uint64_t kIdDuration = 0x4489ull;
constexpr std::uint64_t kIdTracks = 0x1654AE6Bull;
constexpr std::uint64_t kIdTrackEntry = 0xAEull;
constexpr std::uint64_t kIdTrackNumber = 0xD7ull;
constexpr std::uint64_t kIdTrackType = 0x83ull;
constexpr std::uint64_t kIdCodecId = 0x86ull;
constexpr std::uint64_t kIdCodecPrivate = 0x63A2ull;
constexpr std::uint64_t kIdVideo = 0xE0ull;
constexpr std::uint64_t kIdPixelWidth = 0xB0ull;
constexpr std::uint64_t kIdPixelHeight = 0xBAull;
constexpr std::uint64_t kIdAudio = 0xE1ull;
constexpr std::uint64_t kIdSamplingFreq = 0xB5ull;
constexpr std::uint64_t kIdChannels = 0x9Full;
constexpr std::uint64_t kIdCluster = 0x1F43B675ull;
constexpr std::uint64_t kIdClusterTimestamp = 0xE7ull;
constexpr std::uint64_t kIdSimpleBlock = 0xA3ull;
constexpr std::uint64_t kIdBlockGroup = 0xA0ull;
constexpr std::uint64_t kIdBlock = 0xA1ull;

constexpr std::uint64_t kUnknownSize = std::numeric_limits<std::uint64_t>::max();

void setError(std::string* errorOut, std::string msg)
{
	if (errorOut)
		*errorOut = std::move(msg);
}

bool readByte(Elv::Io::Device& dev, std::uint8_t& out)
{
	return dev.read(&out, 1, 1) == 1;
}

bool readVint(Elv::Io::Device& dev, bool keepMarker, std::uint64_t& value, bool& isUnknown)
{
	std::uint8_t first = 0;
	if (!readByte(dev, first) || first == 0)
		return false;
	std::uint8_t mask = 0x80u;
	std::size_t length = 1;
	while (length <= 8 && (first & mask) == 0) {
		mask >>= 1;
		++length;
	}
	if (length > 8)
		return false;
	value = keepMarker ? first : static_cast<std::uint64_t>(first & (mask - 1u));
	std::uint64_t allOnes = static_cast<std::uint64_t>(mask - 1u);
	for (std::size_t i = 1; i < length; ++i) {
		std::uint8_t next = 0;
		if (!readByte(dev, next))
			return false;
		value = (value << 8) | next;
		allOnes = (allOnes << 8) | 0xFFu;
	}
	isUnknown = !keepMarker && (value == allOnes);
	return true;
}

bool readElementHeader(Elv::Io::Device& dev, std::uint64_t& id, std::uint64_t& size,
		std::size_t limitOffset, bool& atLimit)
{
	atLimit = false;
	const long pos = dev.tell();
	if (pos < 0 || static_cast<std::size_t>(pos) >= limitOffset) {
		atLimit = true;
		return false;
	}
	bool dummy = false;
	if (!readVint(dev, true, id, dummy)) {
		atLimit = (static_cast<std::size_t>(dev.tell()) >= limitOffset);
		return false;
	}
	bool unknown = false;
	if (!readVint(dev, false, size, unknown))
		return false;
	if (unknown)
		size = kUnknownSize;
	return true;
}

bool readUint(Elv::Io::Device& dev, std::uint64_t size, std::uint64_t& out)
{
	if (size > 8)
		return false;
	out = 0;
	for (std::uint64_t i = 0; i < size; ++i) {
		std::uint8_t b = 0;
		if (!readByte(dev, b))
			return false;
		out = (out << 8) | b;
	}
	return true;
}

bool readFloat(Elv::Io::Device& dev, std::uint64_t size, double& out)
{
	BigStream stream(dev);
	if (size == 4) {
		float v = 0.0f;
		stream >> v;
		out = static_cast<double>(v);
		return true;
	}
	if (size == 8) {
		double v = 0.0;
		stream >> v;
		out = v;
		return true;
	}
	return false;
}

bool readAscii(Elv::Io::Device& dev, std::uint64_t size, std::string& out)
{
	if (size > 4096u)
		return false;
	out.assign(static_cast<std::size_t>(size), '\0');
	if (size > 0 && dev.read(out.data(), 1, static_cast<std::size_t>(size)) != size)
		return false;
	while (!out.empty() && out.back() == '\0')
		out.pop_back();
	return true;
}

bool skipBytes(Elv::Io::Device& dev, std::uint64_t count)
{
	if (count > static_cast<std::uint64_t>(std::numeric_limits<long>::max()))
		return false;
	return dev.seek(static_cast<long>(count), Elv::Io::SeekOrigin::CUR) == 0;
}

void parseOpusPreSkip(WebmStreamInfo& info)
{
	if (info.audioCodecPrivate.size() < 12u)
		return;
	const std::span<const std::byte> priv(info.audioCodecPrivate);
	const char magic[8] { 'O', 'p', 'u', 's', 'H', 'e', 'a', 'd' };
	if (std::memcmp(priv.data(), magic, 8u) != 0)
		return;
	Euph::Io::ConstBufferDevice dev(priv.subspan(8u, 4u));
	Elv::Io::DataStream<Elv::Util::Endian::Little, Euph::Io::ConstBufferDevice> stream(dev);
	std::uint8_t version = 0;
	std::uint8_t channels = 0;
	std::uint16_t preSkip = 0;
	stream >> version >> channels >> preSkip;
	(void)version;
	info.opusPreSkip = preSkip;
	if (info.audioChannels == 0 && channels > 0)
		info.audioChannels = channels;
}

bool parseBlock(Elv::Io::Device& dev, std::uint64_t size, std::uint64_t clusterTime,
		std::uint64_t scaleNs, bool isSimpleBlock, WebmPacket& packet)
{
	const long startPos = dev.tell();
	if (startPos < 0 || size < 4)
		return false;
	std::uint64_t track = 0;
	bool unknown = false;
	if (!readVint(dev, false, track, unknown) || unknown)
		return false;
	BigStream stream(dev);
	std::int16_t relTime = 0;
	std::uint8_t flags = 0;
	stream >> relTime >> flags;
	const long afterHeader = dev.tell();
	if (afterHeader < startPos)
		return false;
	const std::uint64_t headerBytes = static_cast<std::uint64_t>(afterHeader - startPos);
	if (headerBytes > size)
		return false;
	const std::uint64_t payloadBytes = size - headerBytes;
	packet.trackNumber = track;
	const std::int64_t absTicks = static_cast<std::int64_t>(clusterTime) + relTime;
	packet.ptsSeconds = static_cast<double>(absTicks) * (static_cast<double>(scaleNs) * 1e-9);
	packet.keyframe = isSimpleBlock && ((flags & 0x80u) != 0u);
	packet.payload.resize(static_cast<std::size_t>(payloadBytes));
	if (payloadBytes > 0
		&& dev.read(packet.payload.data(), 1, static_cast<std::size_t>(payloadBytes)) != payloadBytes) {
		return false;
	}
	return true;
}

void writeEbmlId(Elv::Io::Device& dev, std::uint64_t id)
{
	std::uint8_t bytes[8] {};
	std::size_t count = 0;
	std::uint64_t temp = id;
	do {
		bytes[7u - count] = static_cast<std::uint8_t>(temp & 0xFFu);
		temp >>= 8;
		++count;
	} while (temp != 0 && count < 8);
	dev.write(bytes + (8u - count), 1, count);
}

void writeEbmlSize(Elv::Io::Device& dev, std::uint64_t size)
{
	std::size_t length = 1;
	while (length < 8) {
		const std::uint64_t maxVal = (std::uint64_t { 1 } << (7u * length)) - 2u;
		if (size <= maxVal)
			break;
		++length;
	}
	std::uint8_t bytes[8] {};
	for (std::size_t i = 0; i < length; ++i)
		bytes[length - 1u - i] = static_cast<std::uint8_t>((size >> (8u * i)) & 0xFFu);
	bytes[0] |= static_cast<std::uint8_t>(0x80u >> (length - 1u));
	dev.write(bytes, 1, length);
}

void writeEbmlUintElement(Elv::Io::Device& dev, std::uint64_t id, std::uint64_t value)
{
	std::uint8_t bytes[8] {};
	std::size_t count = 0;
	do {
		bytes[7u - count] = static_cast<std::uint8_t>(value & 0xFFu);
		value >>= 8;
		++count;
	} while (value != 0 && count < 8);
	writeEbmlId(dev, id);
	writeEbmlSize(dev, count);
	dev.write(bytes + (8u - count), 1, count);
}

void writeEbmlStringElement(Elv::Io::Device& dev, std::uint64_t id, std::string_view text)
{
	writeEbmlId(dev, id);
	writeEbmlSize(dev, text.size());
	if (!text.empty())
		dev.write(text.data(), 1, text.size());
}

void writeEbmlFloatElement(Elv::Io::Device& dev, std::uint64_t id, double value)
{
	writeEbmlId(dev, id);
	writeEbmlSize(dev, 8u);
	BigStream stream(dev);
	stream << value;
}

void writeEbmlRawElement(Elv::Io::Device& dev, std::uint64_t id, std::span<const std::byte> data)
{
	writeEbmlId(dev, id);
	writeEbmlSize(dev, data.size());
	if (!data.empty())
		dev.write(data.data(), 1, data.size());
}

void writeVintValue(Elv::Io::Device& dev, std::uint64_t value)
{
	writeEbmlSize(dev, value);
}

std::uint8_t clampU8(int value) noexcept
{
	return static_cast<std::uint8_t>(std::clamp(value, 0, 255));
}

} // namespace

bool VideoFrame::valid() const noexcept
{
	if (width == 0 || height == 0 || yStride < width)
		return false;
	const std::size_t uvW = (static_cast<std::size_t>(width) + 1u) / 2u;
	const std::size_t uvH = (static_cast<std::size_t>(height) + 1u) / 2u;
	if (uvStride < uvW)
		return false;
	return yPlane.size() >= static_cast<std::size_t>(yStride) * height
		&& uPlane.size() >= static_cast<std::size_t>(uvStride) * uvH
		&& vPlane.size() >= static_cast<std::size_t>(uvStride) * uvH;
}

void VideoFrame::toRgba8(Euph::Media::Image::DecodeTarget& target) const
{
	if (!valid())
		return;
	target.setFormat(Euph::Media::Image::Format::RGBA8U);
	target.setIsAnimated(false);
	auto& frame = target.addFrame(width, height);
	frame.allocate(Euph::Media::Image::Format::RGBA8U, width, height);
	const std::size_t stride = frame.stride != 0u ? frame.stride : static_cast<std::size_t>(width) * 4u;
	for (std::uint32_t y = 0; y < height; ++y) {
		const std::uint8_t* yRow = yPlane.data() + static_cast<std::size_t>(y) * yStride;
		const std::uint8_t* uRow = uPlane.data() + static_cast<std::size_t>(y / 2u) * uvStride;
		const std::uint8_t* vRow = vPlane.data() + static_cast<std::size_t>(y / 2u) * uvStride;
		std::byte* dst = frame.data.data() + static_cast<std::size_t>(y) * stride;
		for (std::uint32_t x = 0; x < width; ++x) {
			const int yy = static_cast<int>(yRow[x]) - 16;
			const int uu = static_cast<int>(uRow[x / 2u]) - 128;
			const int vv = static_cast<int>(vRow[x / 2u]) - 128;
			const int c = std::max(yy, 0) * 298;
			const int r = (c + 409 * vv + 128) >> 8;
			const int g = (c - 100 * uu - 208 * vv + 128) >> 8;
			const int b = (c + 516 * uu + 128) >> 8;
			dst[x * 4u + 0u] = static_cast<std::byte>(clampU8(r));
			dst[x * 4u + 1u] = static_cast<std::byte>(clampU8(g));
			dst[x * 4u + 2u] = static_cast<std::byte>(clampU8(b));
			dst[x * 4u + 3u] = std::byte { 255u };
		}
	}
}

bool WebmDemuxer::open(Elv::Io::Device& device, std::string* errorOut)
{
	close();
	if (!device.isValid()) {
		setError(errorOut, "WebmDemuxer: device is not open");
		return false;
	}
	const std::size_t fileSize = device.size();
	device.seek(0, Elv::Io::SeekOrigin::SET);
	bool atLimit = false;
	std::uint64_t id = 0;
	std::uint64_t size = 0;
	if (!readElementHeader(device, id, size, fileSize, atLimit) || id != kIdEbml
		|| size == kUnknownSize) {
		setError(errorOut, "WebmDemuxer: missing or invalid EBML header");
		return false;
	}
	const std::size_t ebmlEnd = static_cast<std::size_t>(device.tell()) + static_cast<std::size_t>(size);
	std::string docType;
	while (static_cast<std::size_t>(device.tell()) < ebmlEnd) {
		std::uint64_t subId = 0, subSize = 0;
		if (!readElementHeader(device, subId, subSize, ebmlEnd, atLimit)) {
			if (atLimit)
				break;
			setError(errorOut, "WebmDemuxer: malformed EBML header child");
			return false;
		}
		if (subId == kIdDocType) {
			if (!readAscii(device, subSize, docType)) {
				setError(errorOut, "WebmDemuxer: invalid DocType");
				return false;
			}
		} else if (!skipBytes(device, subSize)) {
			setError(errorOut, "WebmDemuxer: truncated EBML header");
			return false;
		}
	}
	if (docType != "webm" && docType != "matroska") {
		setError(errorOut, "WebmDemuxer: unsupported EBML DocType '" + docType + "'");
		return false;
	}

	if (!readElementHeader(device, id, size, fileSize, atLimit) || id != kIdSegment) {
		setError(errorOut, "WebmDemuxer: missing Segment element");
		return false;
	}
	const std::size_t segStart = static_cast<std::size_t>(device.tell());
	segmentDataEnd_ = (size == kUnknownSize) ? fileSize : std::min(fileSize, segStart + static_cast<std::size_t>(size));
	info_ = WebmStreamInfo {};

	while (static_cast<std::size_t>(device.tell()) < segmentDataEnd_) {
		const std::size_t elemStart = static_cast<std::size_t>(device.tell());
		std::uint64_t subId = 0, subSize = 0;
		if (!readElementHeader(device, subId, subSize, segmentDataEnd_, atLimit)) {
			if (atLimit)
				break;
			setError(errorOut, "WebmDemuxer: malformed Segment child");
			return false;
		}
		const std::size_t payloadStart = static_cast<std::size_t>(device.tell());
		const std::size_t payloadEnd = (subSize == kUnknownSize)
			? segmentDataEnd_
			: std::min(segmentDataEnd_, payloadStart + static_cast<std::size_t>(subSize));

		if (subId == kIdInfo) {
			double rawDuration = 0.0;
			bool hasDuration = false;
			while (static_cast<std::size_t>(device.tell()) < payloadEnd) {
				std::uint64_t cid = 0, csize = 0;
				if (!readElementHeader(device, cid, csize, payloadEnd, atLimit))
					break;
				if (cid == kIdTimestampScale) {
					(void)readUint(device, csize, info_.timestampScaleNs);
				} else if (cid == kIdDuration) {
					hasDuration = readFloat(device, csize, rawDuration);
				} else {
					(void)skipBytes(device, csize);
				}
			}
			if (hasDuration)
				info_.durationSeconds = rawDuration * (static_cast<double>(info_.timestampScaleNs) * 1e-9);
			device.seek(static_cast<long>(payloadEnd), Elv::Io::SeekOrigin::SET);
		} else if (subId == kIdTracks) {
			while (static_cast<std::size_t>(device.tell()) < payloadEnd) {
				std::uint64_t tid = 0, tsize = 0;
				if (!readElementHeader(device, tid, tsize, payloadEnd, atLimit))
					break;
				const std::size_t tEnd = std::min(payloadEnd,
					static_cast<std::size_t>(device.tell()) + static_cast<std::size_t>(tsize));
				if (tid == kIdTrackEntry) {
					std::uint64_t trackNum = 0, trackType = 0;
					std::string codecId;
					std::vector<std::byte> codecPrivate;
					std::uint64_t w = 0, h = 0, ch = 0;
					double sr = 48000.0;
					while (static_cast<std::size_t>(device.tell()) < tEnd) {
						std::uint64_t eid = 0, esize = 0;
						if (!readElementHeader(device, eid, esize, tEnd, atLimit))
							break;
						const std::size_t eEnd = std::min(tEnd,
							static_cast<std::size_t>(device.tell()) + static_cast<std::size_t>(esize));
						if (eid == kIdTrackNumber) {
							(void)readUint(device, esize, trackNum);
						} else if (eid == kIdTrackType) {
							(void)readUint(device, esize, trackType);
						} else if (eid == kIdCodecId) {
							(void)readAscii(device, esize, codecId);
						} else if (eid == kIdCodecPrivate) {
							codecPrivate.resize(static_cast<std::size_t>(esize));
							if (esize > 0)
								(void)device.read(codecPrivate.data(), 1, static_cast<std::size_t>(esize));
						} else if (eid == kIdVideo) {
							while (static_cast<std::size_t>(device.tell()) < eEnd) {
								std::uint64_t vid = 0, vsize = 0;
								if (!readElementHeader(device, vid, vsize, eEnd, atLimit))
									break;
								if (vid == kIdPixelWidth)
									(void)readUint(device, vsize, w);
								else if (vid == kIdPixelHeight)
									(void)readUint(device, vsize, h);
								else
									(void)skipBytes(device, vsize);
							}
						} else if (eid == kIdAudio) {
							while (static_cast<std::size_t>(device.tell()) < eEnd) {
								std::uint64_t aid = 0, asize = 0;
								if (!readElementHeader(device, aid, asize, eEnd, atLimit))
									break;
								if (aid == kIdSamplingFreq)
									(void)readFloat(device, asize, sr);
								else if (aid == kIdChannels)
									(void)readUint(device, asize, ch);
								else
									(void)skipBytes(device, asize);
							}
						} else {
							(void)skipBytes(device, esize);
						}
						device.seek(static_cast<long>(eEnd), Elv::Io::SeekOrigin::SET);
					}
					if (trackType == 1u && info_.videoTrackNumber == 0u) {
						if (codecId == "V_VP8")
							info_.videoCodec = VideoCodec::Vp8;
						else if (codecId == "V_VP9")
							info_.videoCodec = VideoCodec::Vp9;
						if (info_.videoCodec != VideoCodec::Unknown) {
							info_.videoTrackNumber = trackNum;
							info_.width = static_cast<std::uint32_t>(w);
							info_.height = static_cast<std::uint32_t>(h);
						}
					} else if (trackType == 2u && info_.audioTrackNumber == 0u) {
						if (codecId == "A_OPUS") {
							info_.audioCodec = AudioCodec::Opus;
							info_.audioTrackNumber = trackNum;
							info_.audioSampleRate = static_cast<std::uint32_t>(std::llround(sr));
							info_.audioChannels = static_cast<std::uint32_t>(ch);
							info_.audioCodecPrivate = std::move(codecPrivate);
							parseOpusPreSkip(info_);
						}
					}
				}
				device.seek(static_cast<long>(tEnd), Elv::Io::SeekOrigin::SET);
			}
			device.seek(static_cast<long>(payloadEnd), Elv::Io::SeekOrigin::SET);
		} else if (subId == kIdCluster) {
			firstClusterOffset_ = elemStart;
			device.seek(static_cast<long>(elemStart), Elv::Io::SeekOrigin::SET);
			break;
		} else {
			device.seek(static_cast<long>(payloadEnd), Elv::Io::SeekOrigin::SET);
		}
	}

	if (firstClusterOffset_ == 0u)
		firstClusterOffset_ = segmentDataEnd_;
	device_ = &device;
	inCluster_ = false;
	clusterEnd_ = 0;
	currentClusterTime_ = 0;
	return true;
}

void WebmDemuxer::close() noexcept
{
	device_ = nullptr;
	info_ = WebmStreamInfo {};
	segmentDataEnd_ = 0;
	firstClusterOffset_ = 0;
	clusterEnd_ = 0;
	currentClusterTime_ = 0;
	inCluster_ = false;
}

bool WebmDemuxer::rewind(std::string* errorOut)
{
	if (!device_) {
		setError(errorOut, "WebmDemuxer: not open");
		return false;
	}
	if (device_->seek(static_cast<long>(firstClusterOffset_), Elv::Io::SeekOrigin::SET) != 0) {
		setError(errorOut, "WebmDemuxer: seek failed during rewind");
		return false;
	}
	inCluster_ = false;
	clusterEnd_ = 0;
	currentClusterTime_ = 0;
	return true;
}

bool WebmDemuxer::readNextPacket(WebmPacket& out, bool& eof, std::string* errorOut)
{
	eof = false;
	if (!device_) {
		setError(errorOut, "WebmDemuxer: not open");
		return false;
	}
	while (true) {
		if (!inCluster_) {
			bool atLimit = false;
			std::uint64_t id = 0, size = 0;
			if (!readElementHeader(*device_, id, size, segmentDataEnd_, atLimit)) {
				if (atLimit) {
					eof = true;
					return true;
				}
				setError(errorOut, "WebmDemuxer: malformed Cluster header");
				return false;
			}
			const std::size_t start = static_cast<std::size_t>(device_->tell());
			const std::size_t end = (size == kUnknownSize)
				? segmentDataEnd_
				: std::min(segmentDataEnd_, start + static_cast<std::size_t>(size));
			if (id != kIdCluster) {
				device_->seek(static_cast<long>(end), Elv::Io::SeekOrigin::SET);
				continue;
			}
			inCluster_ = true;
			clusterEnd_ = end;
			currentClusterTime_ = 0;
		}

		bool atLimit = false;
		std::uint64_t id = 0, size = 0;
		if (!readElementHeader(*device_, id, size, clusterEnd_, atLimit)) {
			if (atLimit) {
				inCluster_ = false;
				continue;
			}
			setError(errorOut, "WebmDemuxer: malformed Cluster child");
			return false;
		}
		const std::size_t nextPos = (size == kUnknownSize)
			? clusterEnd_
			: std::min(clusterEnd_, static_cast<std::size_t>(device_->tell()) + static_cast<std::size_t>(size));

		if (id == kIdClusterTimestamp) {
			if (!readUint(*device_, size, currentClusterTime_)) {
				setError(errorOut, "WebmDemuxer: invalid Cluster timestamp");
				return false;
			}
			continue;
		}
		if (id == kIdSimpleBlock) {
			if (!parseBlock(*device_, size, currentClusterTime_, info_.timestampScaleNs, true, out)) {
				setError(errorOut, "WebmDemuxer: invalid SimpleBlock");
				return false;
			}
			return true;
		}
		if (id == kIdBlockGroup) {
			bool gotBlock = false;
			while (static_cast<std::size_t>(device_->tell()) < nextPos) {
				std::uint64_t bid = 0, bsize = 0;
				if (!readElementHeader(*device_, bid, bsize, nextPos, atLimit))
					break;
				if (bid == kIdBlock) {
					if (!parseBlock(*device_, bsize, currentClusterTime_, info_.timestampScaleNs, false, out)) {
						setError(errorOut, "WebmDemuxer: invalid Block");
						return false;
					}
					gotBlock = true;
					break;
				}
				(void)skipBytes(*device_, bsize);
			}
			device_->seek(static_cast<long>(nextPos), Elv::Io::SeekOrigin::SET);
			if (gotBlock)
				return true;
			continue;
		}
		device_->seek(static_cast<long>(nextPos), Elv::Io::SeekOrigin::SET);
	}
}

bool writeWebmStream(Elv::Io::Device& device, const WebmStreamInfo& info,
		std::span<const WebmPacket> packets, std::string* errorOut)
{
	if (!device.isValid()) {
		setError(errorOut, "writeWebmStream: device is not open");
		return false;
	}
	const std::uint64_t scaleNs = info.timestampScaleNs != 0 ? info.timestampScaleNs : 1000000ull;

	// Build EBML header.
	Euph::Io::MemoryDevice ebmlBody(Elv::Io::Mode::WRITE);
	writeEbmlUintElement(ebmlBody, 0x4286ull, 1u); // EBMLVersion
	writeEbmlUintElement(ebmlBody, 0x42F7ull, 1u); // EBMLReadVersion
	writeEbmlUintElement(ebmlBody, 0x42F2ull, 4u); // EBMLMaxIDLength
	writeEbmlUintElement(ebmlBody, 0x42F3ull, 8u); // EBMLMaxSizeLength
	writeEbmlStringElement(ebmlBody, kIdDocType, "webm");
	writeEbmlUintElement(ebmlBody, 0x4287ull, 2u); // DocTypeVersion
	writeEbmlUintElement(ebmlBody, 0x4285ull, 2u); // DocTypeReadVersion

	// Build Info element.
	Euph::Io::MemoryDevice infoBody(Elv::Io::Mode::WRITE);
	writeEbmlUintElement(infoBody, kIdTimestampScale, scaleNs);
	if (info.durationSeconds > 0.0)
		writeEbmlFloatElement(infoBody, kIdDuration, info.durationSeconds / (static_cast<double>(scaleNs) * 1e-9));

	// Build Tracks element.
	Euph::Io::MemoryDevice tracksBody(Elv::Io::Mode::WRITE);
	if (info.videoTrackNumber != 0 && info.videoCodec != VideoCodec::Unknown) {
		Euph::Io::MemoryDevice videoBody(Elv::Io::Mode::WRITE);
		writeEbmlUintElement(videoBody, kIdPixelWidth, info.width);
		writeEbmlUintElement(videoBody, kIdPixelHeight, info.height);
		Euph::Io::MemoryDevice entryBody(Elv::Io::Mode::WRITE);
		writeEbmlUintElement(entryBody, kIdTrackNumber, info.videoTrackNumber);
		writeEbmlUintElement(entryBody, kIdTrackType, 1u);
		writeEbmlStringElement(entryBody, kIdCodecId,
			info.videoCodec == VideoCodec::Vp8 ? "V_VP8" : "V_VP9");
		writeEbmlRawElement(entryBody, kIdVideo, videoBody.getBuffer());
		writeEbmlRawElement(tracksBody, kIdTrackEntry, entryBody.getBuffer());
	}
	if (info.audioTrackNumber != 0 && info.audioCodec == AudioCodec::Opus) {
		Euph::Io::MemoryDevice audioBody(Elv::Io::Mode::WRITE);
		writeEbmlFloatElement(audioBody, kIdSamplingFreq,
			static_cast<double>(info.audioSampleRate != 0 ? info.audioSampleRate : 48000u));
		writeEbmlUintElement(audioBody, kIdChannels, info.audioChannels != 0 ? info.audioChannels : 2u);
		Euph::Io::MemoryDevice entryBody(Elv::Io::Mode::WRITE);
		writeEbmlUintElement(entryBody, kIdTrackNumber, info.audioTrackNumber);
		writeEbmlUintElement(entryBody, kIdTrackType, 2u);
		writeEbmlStringElement(entryBody, kIdCodecId, "A_OPUS");
		if (!info.audioCodecPrivate.empty())
			writeEbmlRawElement(entryBody, kIdCodecPrivate, info.audioCodecPrivate);
		writeEbmlRawElement(entryBody, kIdAudio, audioBody.getBuffer());
		writeEbmlRawElement(tracksBody, kIdTrackEntry, entryBody.getBuffer());
	}

	// Build Cluster element.
	Euph::Io::MemoryDevice clusterBody(Elv::Io::Mode::WRITE);
	writeEbmlUintElement(clusterBody, kIdClusterTimestamp, 0u);
	for (const WebmPacket& packet : packets) {
		Euph::Io::MemoryDevice blockBody(Elv::Io::Mode::WRITE);
		writeVintValue(blockBody, packet.trackNumber);
		const std::int64_t ticks = static_cast<std::int64_t>(
			std::llround(packet.ptsSeconds / (static_cast<double>(scaleNs) * 1e-9)));
		const auto relTime = static_cast<std::int16_t>(std::clamp<std::int64_t>(ticks, -32768, 32767));
		BigStream blockStream(blockBody);
		blockStream << relTime << static_cast<std::uint8_t>(packet.keyframe ? 0x80u : 0x00u);
		if (!packet.payload.empty())
			blockBody.write(packet.payload.data(), 1, packet.payload.size());
		writeEbmlRawElement(clusterBody, kIdSimpleBlock, blockBody.getBuffer());
	}

	// Assemble Segment.
	Euph::Io::MemoryDevice segmentBody(Elv::Io::Mode::WRITE);
	writeEbmlRawElement(segmentBody, kIdInfo, infoBody.getBuffer());
	writeEbmlRawElement(segmentBody, kIdTracks, tracksBody.getBuffer());
	writeEbmlRawElement(segmentBody, kIdCluster, clusterBody.getBuffer());

	writeEbmlRawElement(device, kIdEbml, ebmlBody.getBuffer());
	writeEbmlRawElement(device, kIdSegment, segmentBody.getBuffer());
	if (!device.flush()) {
		setError(errorOut, "writeWebmStream: device flush failed");
		return false;
	}
	return true;
}

VideoStreamDecoder::VideoStreamDecoder() = default;

VideoStreamDecoder::~VideoStreamDecoder()
{
	close();
}

VideoStreamDecoder::VideoStreamDecoder(VideoStreamDecoder&& other) noexcept
	: demuxer_(std::move(other.demuxer_))
	, vpxDecoder_(other.vpxDecoder_)
	, opusDecoder_(other.opusDecoder_)
	, vpxInitialized_(other.vpxInitialized_)
	, preSkipRemaining_(other.preSkipRemaining_)
	, videoQueue_(std::move(other.videoQueue_))
	, audioQueue_(std::move(other.audioQueue_))
{
	other.vpxDecoder_ = nullptr;
	other.opusDecoder_ = nullptr;
	other.vpxInitialized_ = false;
	other.preSkipRemaining_ = 0;
}

VideoStreamDecoder& VideoStreamDecoder::operator=(VideoStreamDecoder&& other) noexcept
{
	if (this == &other)
		return *this;
	close();
	demuxer_ = std::move(other.demuxer_);
	vpxDecoder_ = other.vpxDecoder_;
	opusDecoder_ = other.opusDecoder_;
	vpxInitialized_ = other.vpxInitialized_;
	preSkipRemaining_ = other.preSkipRemaining_;
	videoQueue_ = std::move(other.videoQueue_);
	audioQueue_ = std::move(other.audioQueue_);
	other.vpxDecoder_ = nullptr;
	other.opusDecoder_ = nullptr;
	other.vpxInitialized_ = false;
	other.preSkipRemaining_ = 0;
	return *this;
}

bool VideoStreamDecoder::codecsAvailable() noexcept
{
#ifdef MH_EUPH_HAS_WEBM_CODECS
	return true;
#else
	return false;
#endif
}

void VideoStreamDecoder::destroyCodecs() noexcept
{
#ifdef MH_EUPH_HAS_WEBM_CODECS
	if (vpxDecoder_) {
		auto* ctx = static_cast<vpx_codec_ctx_t*>(vpxDecoder_);
		if (vpxInitialized_)
			vpx_codec_destroy(ctx);
		delete ctx;
		vpxDecoder_ = nullptr;
	}
	vpxInitialized_ = false;
	if (opusDecoder_) {
		opus_decoder_destroy(static_cast<OpusDecoder*>(opusDecoder_));
		opusDecoder_ = nullptr;
	}
#endif
	preSkipRemaining_ = 0;
}

bool VideoStreamDecoder::initCodecs(std::string* errorOut)
{
	destroyCodecs();
#ifdef MH_EUPH_HAS_WEBM_CODECS
	const WebmStreamInfo& info = demuxer_.info();
	if (info.videoTrackNumber != 0 && info.videoCodec != VideoCodec::Unknown) {
		vpx_codec_iface_t* iface = info.videoCodec == VideoCodec::Vp8
			? vpx_codec_vp8_dx()
			: vpx_codec_vp9_dx();
		auto* ctx = new vpx_codec_ctx_t {};
		if (vpx_codec_dec_init(ctx, iface, nullptr, 0) != VPX_CODEC_OK) {
			const char* err = vpx_codec_error(ctx);
			setError(errorOut, std::string("VideoStreamDecoder: vpx_codec_dec_init failed: ")
				+ (err ? err : "unknown"));
			delete ctx;
			return false;
		}
		vpxDecoder_ = ctx;
		vpxInitialized_ = true;
	}
	if (info.audioTrackNumber != 0 && info.audioCodec == AudioCodec::Opus) {
		const int rate = 48000;
		const int channels = std::max(1, static_cast<int>(info.audioChannels));
		int err = OPUS_OK;
		OpusDecoder* dec = opus_decoder_create(rate, channels, &err);
		if (!dec || err != OPUS_OK) {
			setError(errorOut, std::string("VideoStreamDecoder: opus_decoder_create failed: ")
				+ opus_strerror(err));
			destroyCodecs();
			return false;
		}
		opusDecoder_ = dec;
		preSkipRemaining_ = info.opusPreSkip;
	}
	return true;
#else
	setError(errorOut, "VideoStreamDecoder: built without libvpx/libopus support");
	return false;
#endif
}

bool VideoStreamDecoder::open(Elv::Io::Device& device, std::string* errorOut)
{
	close();
	if (!demuxer_.open(device, errorOut))
		return false;
	if (!initCodecs(errorOut)) {
		demuxer_.close();
		return false;
	}
	return true;
}

void VideoStreamDecoder::close() noexcept
{
	destroyCodecs();
	videoQueue_.clear();
	audioQueue_.clear();
	demuxer_.close();
}

bool VideoStreamDecoder::rewind(std::string* errorOut)
{
	videoQueue_.clear();
	audioQueue_.clear();
	if (!demuxer_.rewind(errorOut))
		return false;
	return initCodecs(errorOut);
}

VideoStepStatus VideoStreamDecoder::step(std::string* errorOut)
{
	if (!videoQueue_.empty())
		return VideoStepStatus::VideoFrameReady;
	if (!audioQueue_.empty())
		return VideoStepStatus::AudioPacketReady;

#ifdef MH_EUPH_HAS_WEBM_CODECS
	WebmPacket packet;
	bool eof = false;
	if (!demuxer_.readNextPacket(packet, eof, errorOut))
		return VideoStepStatus::Error;
	if (eof)
		return VideoStepStatus::EndOfStream;

	const WebmStreamInfo& info = demuxer_.info();
	if (packet.trackNumber == info.videoTrackNumber && vpxDecoder_) {
		auto* ctx = static_cast<vpx_codec_ctx_t*>(vpxDecoder_);
		if (vpx_codec_decode(ctx,
				reinterpret_cast<const unsigned char*>(packet.payload.data()),
				static_cast<unsigned int>(packet.payload.size()), nullptr, 0) != VPX_CODEC_OK) {
			const char* err = vpx_codec_error(ctx);
			setError(errorOut, std::string("VideoStreamDecoder: vpx_codec_decode failed: ")
				+ (err ? err : "unknown"));
			return VideoStepStatus::Error;
		}
		vpx_codec_iter_t iter = nullptr;
		while (vpx_image_t* img = vpx_codec_get_frame(ctx, &iter)) {
			VideoFrame frame;
			frame.width = img->d_w;
			frame.height = img->d_h;
			frame.ptsSeconds = packet.ptsSeconds;
			frame.yStride = frame.width;
			frame.uvStride = (frame.width + 1u) / 2u;
			const std::uint32_t uvH = (frame.height + 1u) / 2u;
			frame.yPlane.resize(static_cast<std::size_t>(frame.yStride) * frame.height);
			frame.uPlane.resize(static_cast<std::size_t>(frame.uvStride) * uvH);
			frame.vPlane.resize(static_cast<std::size_t>(frame.uvStride) * uvH);
			for (std::uint32_t y = 0; y < frame.height; ++y) {
				std::memcpy(frame.yPlane.data() + y * frame.yStride,
					img->planes[VPX_PLANE_Y] + y * img->stride[VPX_PLANE_Y], frame.width);
			}
			for (std::uint32_t y = 0; y < uvH; ++y) {
				std::memcpy(frame.uPlane.data() + y * frame.uvStride,
					img->planes[VPX_PLANE_U] + y * img->stride[VPX_PLANE_U], frame.uvStride);
				std::memcpy(frame.vPlane.data() + y * frame.uvStride,
					img->planes[VPX_PLANE_V] + y * img->stride[VPX_PLANE_V], frame.uvStride);
			}
			videoQueue_.push_back(std::move(frame));
		}
		return videoQueue_.empty() ? VideoStepStatus::NeedMorePackets : VideoStepStatus::VideoFrameReady;
	}

	if (packet.trackNumber == info.audioTrackNumber && opusDecoder_) {
		auto* dec = static_cast<OpusDecoder*>(opusDecoder_);
		const int channels = std::max(1, static_cast<int>(info.audioChannels));
		constexpr int kMaxFrameSamples = 5760; // 120 ms @ 48 kHz
		std::vector<float> pcm(static_cast<std::size_t>(kMaxFrameSamples * channels));
		const int decodedFrames = opus_decode_float(
			dec,
			reinterpret_cast<const unsigned char*>(packet.payload.data()),
			static_cast<opus_int32>(packet.payload.size()),
			pcm.data(), kMaxFrameSamples, 0);
		if (decodedFrames < 0) {
			setError(errorOut, std::string("VideoStreamDecoder: opus_decode_float failed: ")
				+ opus_strerror(decodedFrames));
			return VideoStepStatus::Error;
		}
		std::uint32_t skip = std::min<std::uint32_t>(preSkipRemaining_, static_cast<std::uint32_t>(decodedFrames));
		preSkipRemaining_ -= skip;
		const std::uint32_t keepFrames = static_cast<std::uint32_t>(decodedFrames) - skip;
		if (keepFrames == 0u)
			return VideoStepStatus::NeedMorePackets;
		AudioPcmPacket out;
		out.ptsSeconds = packet.ptsSeconds;
		out.sampleRate = 48000u;
		out.channels = static_cast<std::uint32_t>(channels);
		out.interleavedSamples.assign(
			pcm.begin() + static_cast<std::ptrdiff_t>(skip * static_cast<std::uint32_t>(channels)),
			pcm.begin() + static_cast<std::ptrdiff_t>(static_cast<std::uint32_t>(decodedFrames) * static_cast<std::uint32_t>(channels)));
		audioQueue_.push_back(std::move(out));
		return VideoStepStatus::AudioPacketReady;
	}
	return VideoStepStatus::NeedMorePackets;
#else
	setError(errorOut, "VideoStreamDecoder: built without libvpx/libopus support");
	return VideoStepStatus::Error;
#endif
}

bool VideoStreamDecoder::takeVideoFrame(VideoFrame& out)
{
	if (videoQueue_.empty())
		return false;
	out = std::move(videoQueue_.front());
	videoQueue_.pop_front();
	return true;
}

bool VideoStreamDecoder::takeAudioPacket(AudioPcmPacket& out)
{
	if (audioQueue_.empty())
		return false;
	out = std::move(audioQueue_.front());
	audioQueue_.pop_front();
	return true;
}

} // namespace Video
} // namespace Media
} // namespace Euph
