/**
 * @file Batch8ETests.cpp
 * @brief Unit tests for Batch 8E: variant .epak resolution, KTX2 Basis transcoder seam,
 *        WebM VP9 + Opus streaming video, and Kaldi input attachments + time-sliced upload staging.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Elvavena/Io/ElvDataStream.hpp>
#include <Elvavena/Io/ElvVersionedArchive.hpp>
#include <Euphemy/Io/EuphMemoryDevice.hpp>
#include <Euphemy/Io/EuphPackageArchive.hpp>
#include <Euphemy/Io/EuphPackageVariant.hpp>
#include <Euphemy/Io/EuphZstd.hpp>
#include <Euphemy/Media/Image/EuphKTX2.hpp>
#include <Euphemy/Media/Video/EuphWebmStream.hpp>
#include <Kaldi/KaldiOperation.hpp>
#include <Kaldi/KldHal.hpp>
#include <Kaldi/KldRenderPassPlan.hpp>
#include <Kaldi/KldUploadScheduler.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/LteKld.hpp>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <vector>

#ifdef MH_EUPH_HAS_WEBM_CODECS
#include <opus/opus.h>
#include <vpx/vp8cx.h>
#include <vpx/vpx_encoder.h>
#endif

namespace {

std::vector<std::byte> toBytes(std::string_view text)
{
	std::vector<std::byte> out(text.size());
	std::memcpy(out.data(), text.data(), text.size());
	return out;
}

std::vector<std::byte> makeVariantManifest(std::string name, std::string platform,
		std::string api, std::string texture, std::int64_t priority = 0)
{
	Euph::Io::MemoryDevice dev(Elv::Io::Mode::WRITE);
	Elv::Io::VersionedArchiveWriter writer(dev, std::move(name), 1);
	if (!platform.empty())
		writer.write(std::string(Euph::Io::PackageVariantPlatformTag), 0x56504C54u, platform);
	if (!api.empty())
		writer.write(std::string(Euph::Io::PackageVariantApiTag), 0x56415049u, api);
	if (!texture.empty())
		writer.write(std::string(Euph::Io::PackageVariantTextureTag), 0x56544558u, texture);
	if (priority != 0)
		writer.write(std::string(Euph::Io::PackageVariantPriorityTag), 0x56505249u, priority);
	REQUIRE(writer.finish());
	return dev.getBuffer();
}

std::vector<std::byte> makeEpakBytes(std::span<const std::byte> manifest,
		const std::vector<std::pair<std::string, std::string>>& files)
{
	Euph::Io::MemoryDevice dev(Elv::Io::Mode::WRITE);
	Euph::Io::PackageArchiveWriter writer(dev, 4096u, 1);
	REQUIRE(writer.setManifest(manifest));
	for (const auto& [path, body] : files) {
		const auto bytes = toBytes(body);
		REQUIRE(writer.addFile(path, bytes));
	}
	REQUIRE(writer.finish());
	return dev.getBuffer();
}

std::vector<std::byte> buildSyntheticBasisKtx2(std::uint32_t scheme, std::uint8_t colorModel,
		std::span<const std::byte> levelBytes, std::span<const std::byte> sgdBytes)
{
	Euph::Io::MemoryDevice dev(Elv::Io::Mode::WRITE);
	Elv::Io::DataStream<Elv::Util::Endian::Little, Euph::Io::MemoryDevice> stream(dev);

	const std::array<std::uint8_t, 12> id {
		0xAB, 0x4B, 0x54, 0x58, 0x20, 0x32, 0x30, 0xBB,
		0x0D, 0x0A, 0x1A, 0x0A
	};
	// Basic DFD block: 4-byte total + 24-byte descriptor header.
	constexpr std::uint32_t dfdTotal = 28u;
	constexpr std::uint32_t dfdOffset = 80u + 24u;
	const std::uint32_t sgdOffset = dfdOffset + dfdTotal;
	const std::uint32_t levelOffset = sgdOffset + static_cast<std::uint32_t>(sgdBytes.size());

	// Header (80 bytes).
	stream << id
		   << std::uint32_t { 0u }   // vkFormat = UNDEFINED
		   << std::uint32_t { 1u }   // typeSize
		   << std::uint32_t { 4u }   // width
		   << std::uint32_t { 4u }   // height
		   << std::uint32_t { 0u }   // depth
		   << std::uint32_t { 0u }   // layerCount
		   << std::uint32_t { 1u }   // faceCount
		   << std::uint32_t { 1u }   // levelCount
		   << scheme                 // supercompressionScheme
		   << dfdOffset << dfdTotal
		   << std::uint32_t { 0u } << std::uint32_t { 0u } // kvd
		   << static_cast<std::uint64_t>(sgdBytes.empty() ? 0u : sgdOffset)
		   << static_cast<std::uint64_t>(sgdBytes.size());

	// Level index (1 level = 24 bytes).
	stream << static_cast<std::uint64_t>(levelOffset)
		   << static_cast<std::uint64_t>(levelBytes.size())
		   << static_cast<std::uint64_t>(scheme == 2u ? 16u : levelBytes.size());

	// DFD (28 bytes).
	stream << dfdTotal
		   << std::uint32_t { 0u }             // vendor=0, type=0
		   << std::uint32_t { 24u << 16 };     // blockSize=24
	stream << colorModel
		   << std::uint8_t { 0u }
		   << std::uint8_t { 1u }
		   << std::uint8_t { 0u };
	stream << std::uint32_t { 0u } << std::uint32_t { 0u } << std::uint32_t { 0u };

	if (!sgdBytes.empty())
		stream << sgdBytes;
	if (!levelBytes.empty())
		stream << levelBytes;
	return dev.getBuffer();
}

} // namespace

TEST_CASE("PackageVariantResolver picks platform/texture-matched .epak entries", "[batch8e][epak][variant]")
{
	using namespace Euph::Io;

	const auto baseBytes = makeEpakBytes(
		makeVariantManifest("base", "", "", "uncompressed", 0),
		{
			{ "textures/wall.png", "base-png" },
			{ "variants/etc2/textures/rock.ktx2", "base-etc2-rock" }
		});
	const auto bcBytes = makeEpakBytes(
		makeVariantManifest("desktop-bc", "linux", "vulkan", "bc", 10),
		{ { "textures/wall.dds", "linux-bc-wall" } });
	const auto astcBytes = makeEpakBytes(
		makeVariantManifest("mobile-astc", "android", "gles", "astc", 10),
		{ { "textures/wall.astc", "android-astc-wall" } });

	MemoryDevice baseDev(Elv::Io::Mode::READ, std::vector<std::byte>(baseBytes));
	MemoryDevice bcDev(Elv::Io::Mode::READ, std::vector<std::byte>(bcBytes));
	MemoryDevice astcDev(Elv::Io::Mode::READ, std::vector<std::byte>(astcBytes));
	PackageArchiveDeviceSource baseSrc(baseDev), bcSrc(bcDev), astcSrc(astcDev);

	auto baseArch = PackageArchiveReader::open(baseSrc);
	auto bcArch = PackageArchiveReader::open(bcSrc);
	auto astcArch = PackageArchiveReader::open(astcSrc);
	REQUIRE(baseArch.ok());
	REQUIRE(bcArch.ok());
	REQUIRE(astcArch.ok());

	PackageVariantResolver resolver;
	resolver.addArchive("base", baseArch.archive.get());
	resolver.addArchive("desktop-bc", bcArch.archive.get());
	resolver.addArchive("mobile-astc", astcArch.archive.get());
	CHECK(resolver.archiveCount() == 3u);

	PackageVariantProfile desktop;
	desktop.platform = "linux";
	desktop.graphicsApi = "vulkan";
	desktop.supportedTextures = { TextureTargetProfile::BC, TextureTargetProfile::Uncompressed };

	const auto desktopResolved = resolver.resolveEntry("textures/wall.png", desktop);
	REQUIRE(desktopResolved.has_value());
	CHECK(desktopResolved->archiveId == "desktop-bc");
	CHECK(desktopResolved->resolvedPath == "textures/wall.dds");
	CHECK(desktopResolved->textureProfile == TextureTargetProfile::BC);

	std::unique_ptr<Elv::Io::Device> opened;
	std::string resolvedPath;
	REQUIRE(resolver.openEntryDevice("textures/wall.png", desktop, opened, &resolvedPath)
		== PackageArchiveStatus::Ok);
	CHECK(resolvedPath == "textures/wall.dds");
	std::string text(opened->size(), '\0');
	REQUIRE(opened->read(text.data(), 1, text.size()) == text.size());
	CHECK(text == "linux-bc-wall");

	PackageVariantProfile mobile;
	mobile.platform = "android";
	mobile.graphicsApi = "gles";
	mobile.supportedTextures = { TextureTargetProfile::ASTC, TextureTargetProfile::ETC2,
		TextureTargetProfile::Uncompressed };
	const auto mobileResolved = resolver.resolveEntry("textures/wall.png", mobile);
	REQUIRE(mobileResolved.has_value());
	CHECK(mobileResolved->archiveId == "mobile-astc");
	CHECK(mobileResolved->resolvedPath == "textures/wall.astc");

	const auto rockResolved = resolver.resolveEntry("textures/rock.ktx2", mobile);
	REQUIRE(rockResolved.has_value());
	CHECK(rockResolved->archiveId == "base");
	CHECK(rockResolved->resolvedPath == "variants/etc2/textures/rock.ktx2");
	CHECK(rockResolved->textureProfile == TextureTargetProfile::ETC2);
}

TEST_CASE("KTX2 Basis seam inspects ETC1S/UASTC and invokes registered transcoder", "[batch8e][ktx2][basis]")
{
	using namespace Euph::Media::Image;
	using namespace Euph::Media::Image::KTX2;

	registerBasisTranscoder({});
	REQUIRE_FALSE(hasBasisTranscoder());

	const std::vector<std::byte> sgd { std::byte { 0x11 }, std::byte { 0x22 }, std::byte { 0x33 }, std::byte { 0x44 } };
	const std::vector<std::byte> etcLevel { std::byte { 0xAA }, std::byte { 0xBB } };
	const auto etcBytes = buildSyntheticBasisKtx2(1u, 163u, etcLevel, sgd);

	// Build a Zstd-compressed UASTC payload (16 uncompressed bytes).
	std::vector<std::byte> uastcRaw(16u, std::byte { 0x5A });
	Euph::Io::MemoryDevice compOut(Elv::Io::Mode::WRITE);
	{
		Euph::Io::ZstdCompressor compressor(&compOut);
		REQUIRE(compressor.write(uastcRaw.data(), 1, uastcRaw.size()) == uastcRaw.size());
		REQUIRE(compressor.flush());
	}
	const auto uastcBytes = buildSyntheticBasisKtx2(2u, 166u, compOut.getBuffer(), {});

	Euph::Io::MemoryDevice etcDev(Elv::Io::Mode::READ, std::vector<std::byte>(etcBytes));
	const ImageInfo etcInfo = inspectContainer(etcDev);
	CHECK(etcInfo.basisFormat == BasisFormat::Etc1s);
	CHECK(etcInfo.sgdByteLength == sgd.size());
	CHECK_THROWS_AS(inspect(etcDev), std::runtime_error);
	DecodeTarget unused;
	CHECK_THROWS_AS(decode(etcDev, unused, Format::B_BC7U), std::runtime_error);

	Euph::Io::MemoryDevice uastcDev(Elv::Io::Mode::READ, std::vector<std::byte>(uastcBytes));
	const ImageInfo uastcInfo = inspectContainer(uastcDev);
	CHECK(uastcInfo.basisFormat == BasisFormat::Uastc);

	bool invoked = false;
	Format seenTarget = Format::INVALID;
	std::size_t seenLevelBytes = 0;
	registerBasisTranscoder([&](const BasisTranscodeRequest& req, DecodeTarget& dst, std::string&) {
		invoked = true;
		seenTarget = req.targetFormat;
		seenLevelBytes = req.levelData.empty() ? 0 : req.levelData[0].size();
		dst.setFormat(req.targetFormat);
		dst.addFrame(req.info.width, req.info.height);
		return true;
	});
	REQUIRE(hasBasisTranscoder());

	DecodeTarget out;
	decode(etcDev, out, Format::B_BC7U);
	CHECK(invoked);
	CHECK(seenTarget == Format::B_BC7U);
	CHECK(seenLevelBytes == etcLevel.size());
	CHECK(out.getFrames().size() == 1u);

	invoked = false;
	DecodeTarget outUastc;
	decode(uastcDev, outUastc, Format::RGBA8U);
	CHECK(invoked);
	CHECK(seenTarget == Format::RGBA8U);
	CHECK(seenLevelBytes == uastcRaw.size());

	registerBasisTranscoder({});
	CHECK_FALSE(hasBasisTranscoder());
}

TEST_CASE("WebM streaming demuxer, VP9+Opus decoder and sync clock work end-to-end", "[batch8e][video][webm]")
{
	using namespace Euph::Media::Video;

	VideoSyncClock clock;
	CHECK(clock.evaluate(1.05, 1.00) == VideoSyncClock::Action::Wait);
	CHECK(clock.evaluate(1.01, 1.00) == VideoSyncClock::Action::Present);
	CHECK(clock.evaluate(0.85, 1.00) == VideoSyncClock::Action::Drop);

#ifdef MH_EUPH_HAS_WEBM_CODECS
	REQUIRE(VideoStreamDecoder::codecsAvailable());

	constexpr std::uint32_t kW = 64u;
	constexpr std::uint32_t kH = 64u;
	constexpr std::uint32_t kChannels = 2u;
	constexpr int kSampleRate = 48000;
	constexpr int kFrameSamples = 960; // 20 ms

	// Encode 2 VP9 frames.
	vpx_codec_enc_cfg_t cfg {};
	REQUIRE(vpx_codec_enc_config_default(vpx_codec_vp9_cx(), &cfg, 0) == VPX_CODEC_OK);
	cfg.g_w = kW;
	cfg.g_h = kH;
	cfg.g_timebase.num = 1;
	cfg.g_timebase.den = 30;
	cfg.g_lag_in_frames = 0;
	cfg.rc_target_bitrate = 200;
	vpx_codec_ctx_t enc {};
	REQUIRE(vpx_codec_enc_init(&enc, vpx_codec_vp9_cx(), &cfg, 0) == VPX_CODEC_OK);

	vpx_image_t raw {};
	REQUIRE(vpx_img_alloc(&raw, VPX_IMG_FMT_I420, kW, kH, 1) != nullptr);
	std::vector<WebmPacket> packets;
	for (int f = 0; f < 2; ++f) {
		std::memset(raw.planes[VPX_PLANE_Y], f == 0 ? 120 : 200,
			static_cast<std::size_t>(raw.stride[VPX_PLANE_Y]) * kH);
		std::memset(raw.planes[VPX_PLANE_U], 128,
			static_cast<std::size_t>(raw.stride[VPX_PLANE_U]) * (kH / 2u));
		std::memset(raw.planes[VPX_PLANE_V], 128,
			static_cast<std::size_t>(raw.stride[VPX_PLANE_V]) * (kH / 2u));
		REQUIRE(vpx_codec_encode(&enc, &raw, f, 1, f == 0 ? VPX_EFLAG_FORCE_KF : 0,
			VPX_DL_REALTIME) == VPX_CODEC_OK);
		vpx_codec_iter_t iter = nullptr;
		while (const vpx_codec_cx_pkt_t* pkt = vpx_codec_get_cx_data(&enc, &iter)) {
			if (pkt->kind == VPX_CODEC_CX_FRAME_PKT) {
				WebmPacket wp;
				wp.trackNumber = 1u;
				wp.ptsSeconds = static_cast<double>(f) / 30.0;
				wp.keyframe = (pkt->data.frame.flags & VPX_FRAME_IS_KEY) != 0;
				wp.payload.resize(pkt->data.frame.sz);
				std::memcpy(wp.payload.data(), pkt->data.frame.buf, pkt->data.frame.sz);
				packets.push_back(std::move(wp));
			}
		}
	}
	vpx_img_free(&raw);
	vpx_codec_destroy(&enc);

	// Encode 1 Opus audio frame (20 ms stereo sine).
	int opusErr = OPUS_OK;
	OpusEncoder* opusEnc = opus_encoder_create(kSampleRate, kChannels, OPUS_APPLICATION_AUDIO, &opusErr);
	REQUIRE(opusEnc != nullptr);
	REQUIRE(opusErr == OPUS_OK);
	std::vector<float> sine(static_cast<std::size_t>(kFrameSamples * kChannels));
	for (int i = 0; i < kFrameSamples; ++i) {
		const float s = 0.25f * std::sin(2.0f * 3.14159265f * 440.0f * static_cast<float>(i) / kSampleRate);
		sine[i * 2] = s;
		sine[i * 2 + 1] = s;
	}
	std::vector<unsigned char> opusBuf(4000u);
	const int opusLen = opus_encode_float(opusEnc, sine.data(), kFrameSamples, opusBuf.data(),
		static_cast<opus_int32>(opusBuf.size()));
	REQUIRE(opusLen > 0);
	opus_encoder_destroy(opusEnc);
	WebmPacket ap;
	ap.trackNumber = 2u;
	ap.ptsSeconds = 0.0;
	ap.keyframe = true;
	ap.payload.resize(static_cast<std::size_t>(opusLen));
	std::memcpy(ap.payload.data(), opusBuf.data(), static_cast<std::size_t>(opusLen));
	packets.push_back(std::move(ap));

	// Minimal OpusHead codec-private header (19 bytes, pre-skip = 120 samples).
	Euph::Io::MemoryDevice opusHead(Elv::Io::Mode::WRITE);
	Elv::Io::DataStream<Elv::Util::Endian::Little, Euph::Io::MemoryDevice> ohStream(opusHead);
	const std::array<char, 8> opusMagic { 'O', 'p', 'u', 's', 'H', 'e', 'a', 'd' };
	ohStream << opusMagic
			 << std::uint8_t { 1u }
			 << static_cast<std::uint8_t>(kChannels)
			 << std::uint16_t { 120u }
			 << std::uint32_t { kSampleRate }
			 << std::uint16_t { 0u }
			 << std::uint8_t { 0u };

	WebmStreamInfo info;
	info.timestampScaleNs = 1000000ull;
	info.durationSeconds = 0.1;
	info.videoTrackNumber = 1u;
	info.videoCodec = VideoCodec::Vp9;
	info.width = kW;
	info.height = kH;
	info.audioTrackNumber = 2u;
	info.audioCodec = AudioCodec::Opus;
	info.audioSampleRate = kSampleRate;
	info.audioChannels = kChannels;
	info.audioCodecPrivate = opusHead.getBuffer();

	Euph::Io::MemoryDevice muxDev(Elv::Io::Mode::WRITE);
	std::string err;
	REQUIRE(writeWebmStream(muxDev, info, packets, &err));

	Euph::Io::MemoryDevice readDev(Elv::Io::Mode::READ, std::vector<std::byte>(muxDev.getBuffer()));
	VideoStreamDecoder decoder;
	REQUIRE(decoder.open(readDev, &err));
	CHECK(decoder.info().videoCodec == VideoCodec::Vp9);
	CHECK(decoder.info().audioCodec == AudioCodec::Opus);
	CHECK(decoder.info().width == kW);
	CHECK(decoder.info().height == kH);
	CHECK(decoder.info().opusPreSkip == 120u);

	int decodedVideo = 0;
	int decodedAudio = 0;
	for (int iter = 0; iter < 16; ++iter) {
		const VideoStepStatus st = decoder.step(&err);
		if (st == VideoStepStatus::EndOfStream)
			break;
		REQUIRE(st != VideoStepStatus::Error);
		if (st == VideoStepStatus::VideoFrameReady) {
			VideoFrame vf;
			REQUIRE(decoder.takeVideoFrame(vf));
			CHECK(vf.valid());
			CHECK(vf.width == kW);
			CHECK(vf.height == kH);
			Euph::Media::Image::DecodeTarget rgba;
			vf.toRgba8(rgba);
			REQUIRE(rgba.getFrames().size() == 1u);
			++decodedVideo;
		} else if (st == VideoStepStatus::AudioPacketReady) {
			AudioPcmPacket pcm;
			REQUIRE(decoder.takeAudioPacket(pcm));
			CHECK(pcm.channels == kChannels);
			CHECK(pcm.sampleRate == kSampleRate);
			// Pre-skip (120) trimmed from 960 = 840 stereo frames.
			CHECK(pcm.interleavedSamples.size() == (kFrameSamples - 120u) * kChannels);
			++decodedAudio;
		}
	}
	CHECK(decodedVideo == 2);
	CHECK(decodedAudio == 1);

	REQUIRE(decoder.rewind(&err));
	CHECK(decoder.step(&err) == VideoStepStatus::VideoFrameReady);
#endif
}

TEST_CASE("Kaldi HAL 1.1 input attachments and time-sliced upload scheduler", "[batch8e][kaldi][subpass][upload]")
{
	// 1. HAL 1.1 capability defaults.
	const Kld::HalCapabilities empty = Kld::halCapabilitiesNone();
	CHECK_FALSE(empty.supportsInputAttachments);
	CHECK(empty.maxInputAttachments == 0u);
	CHECK_FALSE(empty.supportsAsyncTransferQueue);
	CHECK(Kld::KaldiHalVersion1_1.minor == 1u);

	// 2. RenderPassPlan copies inputAttachmentIndices.
	const std::uint32_t s0Colors[] { 0u };
	const std::uint32_t s1Colors[] { 1u };
	const std::uint32_t s1Inputs[] { 0u };
	const Kld::RenderPassSubpass subpasses[] {
		{ s0Colors, 1u, true, nullptr, 0u },
		{ s1Colors, 1u, false, s1Inputs, 1u }
	};
	Kld::RenderPassDescriptor desc {};
	desc.subpasses = subpasses;
	desc.subpassCount = 2u;

	Kld::RenderPassPlan plan;
	plan.begin(desc);
	REQUIRE(plan.hasSubpasses());
	CHECK(plan.inputAttachmentIndices().empty());
	REQUIRE(plan.next());
	REQUIRE(plan.inputAttachmentIndices().size() == 1u);
	CHECK(plan.inputAttachmentIndices()[0] == 0u);

	// 3. Lotte RenderTarget forwards RenderSubpassDescription::inputAttachments.
	Lotte::HandleAllocator hAlloc(std::pmr::get_default_resource());
	Lotte::OpAllocator oAlloc(std::pmr::get_default_resource());
	Lotte::CommandBuffer commands(hAlloc, oAlloc);
	Lotte::Gfx::ResourceFactory factory(commands);
	Lotte::Gfx::RenderTargetDescription rtDesc;
	rtDesc.width = 16;
	rtDesc.height = 16;
	rtDesc.colorFormat = Kld::TextureFormat::RGBA8U;
	rtDesc.extraColorFormats = { Kld::TextureFormat::RGBA8U };
	Lotte::Gfx::RenderTarget target = Lotte::Gfx::RenderTarget::create(factory, rtDesc);
	Lotte::Gfx::RenderSubpassDescription sp[2];
	sp[0].colorAttachmentIndices = s0Colors;
	sp[0].colorAttachmentCount = 1u;
	sp[1].colorAttachmentIndices = s1Colors;
	sp[1].colorAttachmentCount = 1u;
	sp[1].inputAttachments = { 0u };
	{
		auto scope = target.beginPass(commands, {}, sp);
		scope.nextSubpass();
	}
	bool sawInputMeta = false;
	commands.getCommandBuffer().onWriteBuffer([&](const auto& vec) {
		for (const Kld::GfxOp& op : vec) {
			if (op.opcode == Kld::Opcode::BeginRenderPass && op.opt.opBeginRenderPass.descriptor) {
				const auto* d = op.opt.opBeginRenderPass.descriptor;
				if (d->subpassCount == 2u && d->subpasses[1].inputAttachmentCount == 1u
					&& d->subpasses[1].inputAttachmentIndices[0] == 0u) {
					sawInputMeta = true;
				}
			}
		}
	});
	CHECK(sawInputMeta);

	// 4. TimeSlicedUploadQueue budget, forward progress, and cancellation.
	Kld::TimeSlicedUploadQueue queue;
	queue.setBudget({ 16u, 2u });
	queue.setUsedDedicatedTransferQueue(true);
	const std::vector<std::byte> b8(8u, std::byte { 1 });
	const std::vector<std::byte> b12(12u, std::byte { 2 });
	const std::vector<std::byte> b32(32u, std::byte { 3 });
	queue.enqueueBufferUpdate(10u, 0u, b8);
	queue.enqueueBufferUpdate(11u, 0u, b8);
	queue.enqueueBufferUpdate(99u, 0u, b12);
	queue.enqueueTexture2DUpdate(12u, Kld::TextureFormat::RGBA8U, 0u, 0u, 0u, 2u, 4u, b32);
	queue.cancelForHandle(99u);
	CHECK(queue.stats().pendingUploads == 3u);
	CHECK(queue.stats().pendingBytes == 48u);

	std::vector<Kld::HandleId> executed;
	const auto exec = [&executed](const Kld::StagedUploadRequest& req) -> Kld::HalStatus {
		executed.push_back(req.handle);
		return Kld::HalOk;
	};
	REQUIRE(queue.flush(exec).ok());
	REQUIRE(executed.size() == 2u);
	CHECK(executed[0] == 10u);
	CHECK(executed[1] == 11u);
	CHECK(queue.stats().uploadedBytesThisFlush == 16u);
	CHECK(queue.stats().pendingUploads == 1u);

	// Oversized single upload still makes forward progress.
	REQUIRE(queue.flush(exec).ok());
	REQUIRE(executed.size() == 3u);
	CHECK(executed[2] == 12u);
	CHECK(queue.empty());
	CHECK(queue.stats().completedUploads == 3u);
	CHECK(queue.stats().totalUploadedBytes == 48u);
	CHECK(queue.stats().usedDedicatedTransferQueue);
}
