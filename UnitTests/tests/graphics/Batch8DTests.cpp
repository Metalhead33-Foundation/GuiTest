/**
 * @file Batch8DTests.cpp
 * @brief Unit tests for Batch 8D: .lmodel descriptor, LOD crossfade, progressive mip streaming,
 *        async ScenePager streaming wiring, and .lprobe/.lfog/.lsky codecs + GPU uploads.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Elvavena/Util/Concurrency/ElvThreadPool.hpp>
#include <Euphemy/Asset/EuphAssetRuntime.hpp>
#include <Euphemy/Io/EuphMemoryDevice.hpp>
#include <Euphemy/Media/Image/EuphImageDecodeTarget.hpp>
#include <Lotte/Asset/LteGpuAssetStreamer.hpp>
#include <Lotte/Asset/LteModelFormat.hpp>
#include <Lotte/GFX/LteLod.hpp>
#include <Lotte/GFX/LteMeshFormat.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/GFX/LteWorldDataFormat.hpp>
#include <Lotte/Scene/LteScenePaging.hpp>
#include <Lotte/Scene/LteSceneStreaming.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace {

std::vector<Kld::GfxOp> recordedOps(Lotte::CommandBuffer& commands)
{
	std::vector<Kld::GfxOp> ops;
	commands.getCommandBuffer().onWriteBuffer(
		[&ops](const auto& vec) { ops.assign(vec.begin(), vec.end()); });
	return ops;
}

Lotte::Gfx::MeshData makeTriangleMesh(const std::string& name, float scale)
{
	using Lotte::Gfx::VertexChannel;
	const Lotte::Gfx::VertexLayout layout = Lotte::Gfx::VertexLayoutBuilder {}
		.with(VertexChannel::Position)
		.with(VertexChannel::Normal)
		.build();
	Lotte::Gfx::MeshData mesh(layout);
	mesh.setName(name);
	const std::array<glm::fvec3, 3> positions {
		glm::fvec3 { 0.0f, 0.0f, 0.0f },
		glm::fvec3 { scale, 0.0f, 0.0f },
		glm::fvec3 { 0.0f, scale, 0.0f }
	};
	const float normal[3] { 0.0f, 0.0f, 1.0f };
	for (const glm::fvec3& pos : positions) {
		const std::uint32_t v = mesh.pushVertex();
		const float p[3] { pos.x, pos.y, pos.z };
		mesh.setVertexChannel(v, VertexChannel::Position, p);
		mesh.setVertexChannel(v, VertexChannel::Normal, normal);
	}
	const std::uint32_t sub = mesh.openSubmesh(0u, 0);
	(void)sub;
	const std::array<std::uint32_t, 3> indices { 0u, 1u, 2u };
	mesh.appendIndices(indices);
	mesh.closeSubmesh();
	return mesh;
}

std::vector<std::byte> serializeMesh(const Lotte::Gfx::MeshData& mesh)
{
	Euph::Io::MemoryDevice writer(Elv::Io::Mode::WRITE);
	const auto res = Lotte::Gfx::writeMesh(writer, mesh);
	REQUIRE(res.ok());
	return writer.getBuffer();
}

std::shared_ptr<Euph::Media::Image::DecodeTarget> makeRgba8Target(unsigned width, unsigned height,
		std::uint8_t baseR = 200u)
{
	auto target = std::make_shared<Euph::Media::Image::DecodeTarget>();
	target->setFormat(Euph::Media::Image::Format::RGBA8U);
	auto& frame = target->addFrame(width, height);
	frame.allocate(Euph::Media::Image::Format::RGBA8U, width, height);
	for (unsigned y = 0; y < height; ++y) {
		for (unsigned x = 0; x < width; ++x) {
			const std::size_t off = (static_cast<std::size_t>(y) * width + x) * 4u;
			frame.data[off + 0u] = static_cast<std::byte>((baseR + x) & 0xFFu);
			frame.data[off + 1u] = static_cast<std::byte>((y * 17u) & 0xFFu);
			frame.data[off + 2u] = std::byte { 64u };
			frame.data[off + 3u] = std::byte { 255u };
		}
	}
	return target;
}

} // namespace

TEST_CASE("ModelRecord .lmodel round-trips, validates and loads LOD meshes", "[batch8d][model]")
{
	using namespace Lotte::Asset;

	ModelRecord model;
	model.name = "hero_knight";
	model.skeleton = "chars/humanoid.lskel";
	model.skin = "chars/knight.lskin";
	model.morph = "chars/knight_face.lmorph";
	model.shadowBias = 1.5f;
	model.lods = {
		{ "chars/knight_lod0.lmesh", 40.0f, 1.0f },
		{ "chars/knight_lod1.lmesh", 12.0f, 1.25f },
		{ "chars/knight_lod2.lmesh", 0.0f, 1.5f }
	};
	model.materials = {
		{ 0u, "mats/steel.lss", "armor" },
		{ 2u, "mats/cloth.lss", "cape" }
	};
	model.defaultClips = { "anims/idle.lanim", "anims/walk.lanim" };
	model.viseme = "chars/knight.lvis";
	model.visemeMap = "chars/knight.lvmap";

	Euph::Io::MemoryDevice writer(Elv::Io::Mode::WRITE);
	const RecordWriteResult wrote = writeModelRecord(writer, model);
	REQUIRE(wrote.ok());
	std::vector<std::byte> bytes = writer.getBuffer();

	Euph::Io::MemoryDevice reader(Elv::Io::Mode::READ, std::vector<std::byte>(bytes));
	const ModelReadResult read = readModelRecord(reader);
	REQUIRE(read.ok());
	const ModelRecord& out = *read.record;
	CHECK(out.name == model.name);
	CHECK(out.skeleton == model.skeleton);
	CHECK(out.skin == model.skin);
	CHECK(out.morph == model.morph);
	CHECK(out.shadowBias == Catch::Approx(1.5f));
	REQUIRE(out.lods.size() == 3u);
	CHECK(out.lods[1].mesh == "chars/knight_lod1.lmesh");
	CHECK(out.lods[1].minScreenError == Catch::Approx(12.0f));
	CHECK(out.lods[1].shadowBiasScale == Catch::Approx(1.25f));
	REQUIRE(out.materials.size() == 2u);
	REQUIRE(out.findMaterialBinding(2u) != nullptr);
	CHECK(out.findMaterialBinding(2u)->materialName == "cape");
	CHECK(out.findMaterialBinding(9u) == nullptr);
	CHECK(out.defaultClips == model.defaultClips);
	CHECK(out.viseme == model.viseme);
	CHECK(out.visemeMap == model.visemeMap);

	const Lotte::Gfx::LodChain chain = out.toLodChain();
	REQUIRE(chain.thresholds.size() == 2u);
	CHECK(chain.thresholds[0] == Catch::Approx(40.0f));
	CHECK(chain.thresholds[1] == Catch::Approx(12.0f));
	CHECK(chain.shadowBias == Catch::Approx(1.5f));

	SECTION("loads referenced .lmesh files into LodMeshChain")
	{
		std::unordered_map<std::string, std::vector<std::byte>> files;
		files["chars/knight_lod0.lmesh"] = serializeMesh(makeTriangleMesh("lod0", 1.0f));
		files["chars/knight_lod1.lmesh"] = serializeMesh(makeTriangleMesh("lod1", 2.0f));
		files["chars/knight_lod2.lmesh"] = serializeMesh(makeTriangleMesh("lod2", 3.0f));
		std::string error;
		const auto loaded = loadModelLodMeshChain(
			out,
			[&files](std::string_view path) -> std::unique_ptr<Elv::Io::Device> {
				const auto it = files.find(std::string(path));
				if (it == files.end())
					return nullptr;
				return std::make_unique<Euph::Io::MemoryDevice>(Elv::Io::Mode::READ,
					std::vector<std::byte>(it->second));
			},
			&error);
		REQUIRE(loaded.has_value());
		CHECK(loaded->levelCount() == 3u);
		CHECK(loaded->mesh(0)->name() == "lod0");
		CHECK(loaded->mesh(1)->name() == "lod1");
		CHECK(loaded->mesh(2)->name() == "lod2");
	}

	SECTION("rejects invalid magic, version, flags, truncation and bad layout")
	{
		auto badMagic = bytes;
		badMagic[0] = std::byte { 'X' };
		Euph::Io::MemoryDevice dMagic(Elv::Io::Mode::READ, std::move(badMagic));
		CHECK(readModelRecord(dMagic).status == RecordStatus::BadMagic);

		auto badVer = bytes;
		badVer[5] = std::byte { 2 };
		Euph::Io::MemoryDevice dVer(Elv::Io::Mode::READ, std::move(badVer));
		CHECK(readModelRecord(dVer).status == RecordStatus::BadVersion);

		auto badFlags = bytes;
		badFlags[9] = std::byte { 1 };
		Euph::Io::MemoryDevice dFlags(Elv::Io::Mode::READ, std::move(badFlags));
		CHECK(readModelRecord(dFlags).status == RecordStatus::BadFlags);

		auto truncated = bytes;
		truncated.resize(truncated.size() / 2u);
		Euph::Io::MemoryDevice dTrunc(Elv::Io::Mode::READ, std::move(truncated));
		CHECK(readModelRecord(dTrunc).status == RecordStatus::Truncated);

		ModelRecord bad = model;
		bad.name.clear();
		Euph::Io::MemoryDevice wBad(Elv::Io::Mode::WRITE);
		CHECK(writeModelRecord(wBad, bad).status == RecordStatus::BadLayout);

		bad = model;
		bad.lods[0].minScreenError = 5.0f;
		bad.lods[1].minScreenError = 10.0f;
		Euph::Io::MemoryDevice wMono(Elv::Io::Mode::WRITE);
		CHECK(writeModelRecord(wMono, bad).status == RecordStatus::BadLayout);

		bad = model;
		bad.materials.push_back({ 0u, "mats/dup.lss", "dup" });
		Euph::Io::MemoryDevice wDup(Elv::Io::Mode::WRITE);
		CHECK(writeModelRecord(wDup, bad).status == RecordStatus::BadLayout);
	}
}

TEST_CASE("LodCrossfadeSelector transitions, reverses and partitions pixels cleanly", "[batch8d][lod]")
{
	using namespace Lotte::Gfx;

	LodChain chain;
	chain.thresholds = { 40.0f, 15.0f };
	LodCrossfadeSelector selector(0.5f, 0.1f, 0u);

	auto r0 = selector.update(chain, 60.0f, 0.016f);
	CHECK(r0.currentLevel == 0u);
	CHECK_FALSE(r0.isCrossfading());
	CHECK(r0.incomingAlpha() == Catch::Approx(1.0f));
	CHECK(r0.outgoingAlpha() == Catch::Approx(0.0f));

	// Drop clearly below hysteresis boundary (40 * 0.9 = 36).
	auto r1 = selector.update(chain, 25.0f, 0.0f);
	CHECK(r1.isCrossfading());
	CHECK(r1.previousLevel == 0u);
	CHECK(r1.currentLevel == 1u);
	CHECK(r1.blend == Catch::Approx(0.0f));

	auto r2 = selector.update(chain, 25.0f, 0.25f);
	CHECK(r2.isCrossfading());
	CHECK(r2.blend == Catch::Approx(0.5f));

	// Reverse back to LOD 0 mid-fade (> 40 * 1.1 = 44).
	auto r3 = selector.update(chain, 55.0f, 0.0f);
	CHECK(r3.isCrossfading());
	CHECK(r3.previousLevel == 1u);
	CHECK(r3.currentLevel == 0u);
	CHECK(r3.blend == Catch::Approx(0.5f));

	auto r4 = selector.update(chain, 55.0f, 0.3f);
	CHECK_FALSE(r4.isCrossfading());
	CHECK(r4.currentLevel == 0u);
	CHECK(r4.blend == Catch::Approx(1.0f));

	// Zero-duration selector snaps immediately.
	selector.setDurationSeconds(0.0f);
	auto snap = selector.update(chain, 5.0f, 0.016f);
	CHECK_FALSE(snap.isCrossfading());
	CHECK(snap.currentLevel == 2u);

	// Screen-space and object-space dither stipple partition pixels exactly.
	std::size_t keptScreen = 0;
	std::size_t keptObject = 0;
	constexpr int kGrid = 32;
	for (int y = 0; y < kGrid; ++y) {
		for (int x = 0; x < kGrid; ++x) {
			const glm::fvec2 px(static_cast<float>(x), static_cast<float>(y));
			const bool inS = lodCrossfadeKeepIncoming(0.35f, px, 3u);
			const bool outS = lodCrossfadeKeepOutgoing(0.35f, px, 3u);
			CHECK(inS != outS);
			if (inS)
				++keptScreen;

			const glm::vec3 obj(static_cast<float>(x) * 0.13f, static_cast<float>(y) * 0.17f, 0.2f);
			const bool inO = lodCrossfadeKeepIncomingObjectSpace(0.35f, obj, 0.05f, 7u);
			const bool outO = lodCrossfadeKeepOutgoingObjectSpace(0.35f, obj, 0.05f, 7u);
			CHECK(inO != outO);
			if (inO)
				++keptObject;
		}
	}
	const float fracScreen = static_cast<float>(keptScreen) / float(kGrid * kGrid);
	const float fracObject = static_cast<float>(keptObject) / float(kGrid * kGrid);
	CHECK(fracScreen == Catch::Approx(0.35f).margin(0.08f));
	CHECK(fracObject == Catch::Approx(0.35f).margin(0.08f));

	// loadLodMeshChain + selectCrossfade
	const std::vector<std::byte> m0 = serializeMesh(makeTriangleMesh("m0", 1.0f));
	const std::vector<std::byte> m1 = serializeMesh(makeTriangleMesh("m1", 0.5f));
	Euph::Io::MemoryDevice d0(Elv::Io::Mode::READ, std::vector<std::byte>(m0));
	Euph::Io::MemoryDevice d1(Elv::Io::Mode::READ, std::vector<std::byte>(m1));
	std::array<Elv::Io::Device*, 2> devs { &d0, &d1 };
	LodChain twoChain;
	twoChain.thresholds = { 20.0f };
	std::string err;
	auto meshChain = loadLodMeshChain(twoChain, devs, &err);
	REQUIRE(meshChain.has_value());
	CHECK(meshChain->levelCount() == 2u);
	LodCrossfadeSelector fade(0.4f, 0.05f, 0u);
	const auto closeDraw = meshChain->selectCrossfade(fade, { 0.0f, 0.0f, 2.0f },
		{ 0.0f, 0.0f, 0.0f }, 1.0f, 1.0f, 720.0f, 0.016f);
	REQUIRE(closeDraw.incoming != nullptr);
	CHECK(closeDraw.incomingLevel == 0u);
	CHECK_FALSE(closeDraw.isCrossfading());
	const auto farDraw = meshChain->selectCrossfade(fade, { 0.0f, 0.0f, 200.0f },
		{ 0.0f, 0.0f, 0.0f }, 1.0f, 1.0f, 720.0f, 0.016f);
	CHECK(farDraw.isCrossfading());
	CHECK(farDraw.outgoingLevel == 0u);
	CHECK(farDraw.incomingLevel == 1u);
}

TEST_CASE("GpuAssetStreamer supports progressive per-mip upload, upgrade, downgrade and rollback", "[batch8d][gpu][streamer]")
{
	using namespace Lotte::Asset;

	const auto base = makeRgba8Target(8u, 8u, 100u);
	const auto pyramid = buildMipPyramidDecodeTarget(*base, 8u);
	REQUIRE(pyramid->getFrames().size() == 4u); // 8x8, 4x4, 2x2, 1x1
	CHECK(pyramid->getFrame(0).width == 8u);
	CHECK(pyramid->getFrame(1).width == 4u);
	CHECK(pyramid->getFrame(2).width == 2u);
	CHECK(pyramid->getFrame(3).width == 1u);

	Euph::Asset::ResourceRegistry registry;
	const Euph::Asset::AssetId id = 42u;
	REQUIRE(registry.create(Euph::Asset::ResourceKind::Image, id).id == id);
	REQUIRE(registry.setState(id, Euph::Asset::ResidencyState::Requested));
	REQUIRE(registry.setState(id, Euph::Asset::ResidencyState::LoadingIO));
	REQUIRE(registry.setState(id, Euph::Asset::ResidencyState::Decoding));
	REQUIRE(registry.setState(id, Euph::Asset::ResidencyState::Resident));
	registry.setPayload(id, makeDecodeTargetPayload(base));

	GpuAssetStreamer streamer(registry);
	TextureUploadOptions opts;
	opts.mipLevels = 8u;
	opts.progressiveMips = true;
	opts.initialMipStart = TextureUploadOptions::CoarsestMip;
	REQUIRE(streamer.requestTexture(id, opts));

	auto batch0 = streamer.recordUploads();
	REQUIRE(batch0.uploads.size() == 1u);
	const Kld::HandleId texHandle = batch0.uploads[0].handle;
	REQUIRE(texHandle != 0u);
	CHECK(batch0.uploads[0].gpuBytes == 4u); // 1x1 RGBA8
	streamer.commitUploads(batch0);
	CHECK(streamer.residentMipStart(id) == 3u);
	CHECK(streamer.totalMipLevels(id) == 4u);
	CHECK(streamer.currentUsage() == 4u);

	// Upgrade to mip 0 in place: handle must be preserved and ResizeTexture2D recorded.
	REQUIRE(streamer.requestTextureMipLevel(id, 0u));
	auto batchUp = streamer.recordUploads();
	REQUIRE(batchUp.uploads.size() == 1u);
	CHECK(batchUp.uploads[0].handle == texHandle);
	// Existing coarse mip stays visible while upgrade is in flight.
	CHECK(streamer.handle(id) == texHandle);
	const auto opsUp = recordedOps(*batchUp.commands);
	bool sawResize = false;
	std::size_t updateCount = 0u;
	for (const Kld::GfxOp& op : opsUp) {
		if (op.opcode == Kld::Opcode::ResizeTexture2D && op.opt.opResizeTexture2D.id == texHandle)
			sawResize = true;
		if (op.opcode == Kld::Opcode::UpdateTexture2D && op.opt.opUpdateTexture2D.id == texHandle)
			++updateCount;
	}
	CHECK(sawResize);
	CHECK(updateCount >= 4u);
	streamer.commitUploads(batchUp);
	CHECK(streamer.residentMipStart(id) == 0u);
	CHECK(streamer.currentUsage() == (8u * 8u + 4u * 4u + 2u * 2u + 1u) * 4u);

	// Downgrade back to mip 2 (2x2 + 1x1 = 20 bytes) and commit.
	REQUIRE(streamer.requestTextureMipLevel(id, 2u));
	auto batchDown = streamer.recordUploads();
	REQUIRE(batchDown.uploads.size() == 1u);
	CHECK(batchDown.uploads[0].handle == texHandle);
	streamer.commitUploads(batchDown);
	CHECK(streamer.residentMipStart(id) == 2u);
	CHECK(streamer.currentUsage() == 20u);

	// Failed upgrade rolls back to previous resident mip without dropping handle.
	REQUIRE(streamer.requestTextureMipLevel(id, 0u));
	auto batchFail = streamer.recordUploads();
	REQUIRE(batchFail.uploads.size() == 1u);
	streamer.failUploads(batchFail, GpuFailureReason::BackendRejected, "oom");
	CHECK(streamer.state(id) == GpuResidencyState::Resident);
	CHECK(streamer.handle(id) == texHandle);
	CHECK(streamer.residentMipStart(id) == 2u);
	CHECK(streamer.currentUsage() == 20u);
}

TEST_CASE("StreamingScenePageProvider wires ScenePager to StreamingScheduler and GpuAssetStreamer", "[batch8d][paging][streaming]")
{
	using namespace Euph::Asset;
	using namespace Lotte::Asset;
	using namespace Lotte::Scene;

	AssetCatalog catalog;
	for (AssetId id : { AssetId { 1u }, AssetId { 2u } }) {
		AssetRecord rec;
		rec.id = id;
		rec.path = "mem://" + std::to_string(id);
		rec.offset = 0;
		rec.storedSize = 16;
		rec.type = id == 1u ? "bytes" : "decode-target";
		catalog.addRecord(rec);
	}

	ResourceRegistry registry;
	ResidencyManager residency(registry, &catalog);
	Elv::Util::ThreadPool pool(1);
	StreamingScheduler scheduler(
		catalog, registry, pool,
		[](const AssetRecord& record) -> Elv::Io::sDevice {
			std::vector<std::byte> payload(static_cast<std::size_t>(record.storedSize),
				static_cast<std::byte>(record.id));
			return std::make_shared<Euph::Io::MemoryDevice>(Elv::Io::Mode::READ, std::move(payload));
		},
		[](const AssetRecord& record, std::span<const std::byte> bytes) -> DecodedAsset {
			DecodedAsset decoded;
			if (record.id == 2u) {
				auto img = makeRgba8Target(4u, 4u, 50u);
				decoded.payload = makeDecodeTargetPayload(img);
				decoded.cpuBytes = decoded.payload.bytes;
				decoded.kind = ResourceKind::Image;
			} else {
				decoded.payload = makeBytePayload({ bytes.begin(), bytes.end() }, "bytes");
				decoded.cpuBytes = bytes.size();
				decoded.kind = ResourceKind::Blob;
			}
			return decoded;
		});

	GpuAssetStreamer gpu(registry);
	auto provider = std::make_shared<StreamingScenePageProvider>(
		registry, scheduler, &gpu,
		[](const ScenePageRequest& req, const PageAssetBinding& binding,
		   const ResourceRegistry&, const GpuAssetStreamer* streamer) -> std::shared_ptr<SceneNode> {
			if (!streamer || !streamer->handle(binding.gpuTextureAssets[0]).has_value())
				return nullptr;
			return std::make_shared<SceneGroup>(req.pageKey);
		},
		&residency);

	PageAssetBinding binding;
	binding.pageKey = "zone_a";
	binding.gpuBufferAssets = { 1u };
	binding.gpuTextureAssets = { 2u };
	provider->registerPage(binding);

	auto proxy = std::make_shared<SceneProxy>("zone_a", provider, "proxy_a");
	proxy->setLocalMatrix(glm::translate(glm::dmat4(1.0), glm::dvec3(5.0, 0.0, 0.0)));
	proxy->refreshWorldTransform();

	ScenePager pager;
	pager.add(proxy);
	ScenePagePolicy policy;
	policy.maxResidentPages = 2;
	policy.maxResidentDistance = 20.0;

	// First update kicks off CPU streaming -> Loading.
	const ScenePagerStats s0 = pager.update({ 0.0, 0.0, 0.0 }, 1u, policy);
	CHECK(s0.loading == 1u);
	CHECK(s0.resident == 0u);
	CHECK(proxy->residency() == ScenePageResidency::Loading);

	// Pump CPU scheduler until both CPU assets are resident.
	for (int i = 0; i < 100 && (registry.state(1u) != ResidencyState::Resident
			|| registry.state(2u) != ResidencyState::Resident); ++i) {
		scheduler.pollCompletions();
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	REQUIRE(registry.state(1u) == ResidencyState::Resident);
	REQUIRE(registry.state(2u) == ResidencyState::Resident);

	// Next pager update queues GPU uploads and remains Loading.
	const ScenePagerStats s1 = pager.update({ 0.0, 0.0, 0.0 }, 2u, policy);
	CHECK(s1.loading == 1u);
	CHECK(gpu.pendingUploads() == 2u);

	// Record & commit GPU uploads.
	auto batch = gpu.recordUploads();
	REQUIRE(batch.uploads.size() == 2u);
	gpu.commitUploads(batch);

	// Next pager update attaches the subtree -> Resident.
	const ScenePagerStats s2 = pager.update({ 0.0, 0.0, 0.0 }, 3u, policy);
	CHECK(s2.loaded == 1u);
	CHECK(s2.resident == 1u);
	CHECK(s2.loading == 0u);
	CHECK(proxy->residency() == ScenePageResidency::Resident);
	CHECK(provider->activePageCount() == 1u);
	CHECK(gpu.strongRefs(1u) == 1u);
	CHECK(gpu.strongRefs(2u) == 1u);

	// Moving far away evicts the page and releases strong refs (marking resources evictable).
	const ScenePagerStats s3 = pager.update({ 100.0, 0.0, 0.0 }, 4u, policy);
	CHECK(s3.unloaded == 1u);
	CHECK(s3.resident == 0u);
	CHECK(proxy->residency() == ScenePageResidency::Unloaded);
	CHECK(gpu.strongRefs(1u) == 0u);
	CHECK(gpu.strongRefs(2u) == 0u);
	CHECK(gpu.state(1u) == GpuResidencyState::Evictable);
	CHECK(gpu.state(2u) == GpuResidencyState::Evictable);
}

TEST_CASE("World payload codecs (.lprobe, .lfog, .lsky) round-trip and record GPU uploads", "[batch8d][world][probes]")
{
	using namespace Lotte::Gfx;
	using namespace Lotte::Material;

	Lotte::HandleAllocator handleAlloc(std::pmr::get_default_resource());
	Lotte::OpAllocator opAlloc(std::pmr::get_default_resource());
	Lotte::CommandBuffer commands(handleAlloc, opAlloc);
	ResourceFactory factory(commands);

	// 1. .lprobe (IrradianceProbeGrid)
	IrradianceProbeGrid grid({ -2.0f, 0.0f, -2.0f }, { 2.0f, 4.0f, 2.0f }, { 2u, 2u, 2u },
		{ 0.1f, 0.2f, 0.3f });
	ShIrradiance sh;
	sh.coefficients[0] = { 0.5f, 0.6f, 0.7f };
	sh.coefficients[1] = { 0.1f, -0.1f, 0.05f };
	REQUIRE(grid.setProbeSh({ 1u, 0u, 1u }, sh));

	Euph::Io::MemoryDevice probeW(Elv::Io::Mode::WRITE);
	REQUIRE(writeProbeGrid(probeW, grid).ok());
	Euph::Io::MemoryDevice probeR(Elv::Io::Mode::READ, std::vector<std::byte>(probeW.getBuffer()));
	const ProbeGridReadResult probeRead = readProbeGrid(probeR);
	REQUIRE(probeRead.ok());
	CHECK(probeRead.grid->counts() == glm::uvec3(2u, 2u, 2u));
	CHECK(probeRead.grid->fallback().x == Catch::Approx(0.1f));
	const ShIrradiance gotSh = probeRead.grid->probeSh({ 1u, 0u, 1u });
	CHECK(gotSh.coefficients[0].y == Catch::Approx(0.6f));
	CHECK(gotSh.coefficients[1].y == Catch::Approx(-0.1f));

	const auto packedProbes = packProbeGridGpuData(*probeRead.grid);
	CHECK(packedProbes.size() == 8u * ShProbeFloat4s);
	Lotte::Buffer probeBuf = uploadProbeGridBuffer(factory, *probeRead.grid);
	CHECK(probeBuf.id() != 0u);

	// 2. .lfog (FogVolumeScene)
	FogVolumeScene fogScene;
	fogScene.ambientDensity = 0.02f;
	fogScene.ambientScattering = { 0.4f, 0.5f, 0.6f };
	fogScene.volumes.push_back({ { 1.0f, 2.0f, 3.0f }, { 2.0f, 1.0f, 2.0f }, 0.25f, 0.5f,
		{ 0.9f, 0.8f, 0.7f } });

	Euph::Io::MemoryDevice fogW(Elv::Io::Mode::WRITE);
	REQUIRE(writeFogVolumeScene(fogW, fogScene).ok());
	Euph::Io::MemoryDevice fogR(Elv::Io::Mode::READ, std::vector<std::byte>(fogW.getBuffer()));
	const FogSceneReadResult fogRead = readFogVolumeScene(fogR);
	REQUIRE(fogRead.ok());
	CHECK(fogRead.scene->ambientDensity == Catch::Approx(0.02f));
	REQUIRE(fogRead.scene->volumes.size() == 1u);
	CHECK(fogRead.scene->volumes[0].density == Catch::Approx(0.25f));
	CHECK(fogRead.scene->volumes[0].centre.z == Catch::Approx(3.0f));

	Lotte::Texture fogTex = bakeAndUploadFogVolume(factory, *fogRead.scene,
		{ -4.0f, 0.0f, -4.0f }, { 4.0f, 4.0f, 4.0f }, { 4u, 4u, 4u });
	CHECK(fogTex.id() != 0u);

	// 3. .lsky (SkyShellRecord with embedded cubemap)
	SkyShellRecord sky;
	sky.shell.outer = 10.0f;
	sky.shell.cloudHeight = 5.0f;
	sky.shell.inner = 1.0f;
	sky.shell.cloudScroll = { 0.02f, 0.01f };
	sky.shell.cloudOpacity = 0.7f;
	sky.skyCubemap = "env/day_sky.ktx2";
	sky.cloudCubemap = "env/clouds.ktx2";
	sky.embeddedSky = CubemapImage::constant(2u, { 0.2f, 0.4f, 0.9f });

	Euph::Io::MemoryDevice skyW(Elv::Io::Mode::WRITE);
	REQUIRE(writeSkyShell(skyW, sky).ok());
	Euph::Io::MemoryDevice skyR(Elv::Io::Mode::READ, std::vector<std::byte>(skyW.getBuffer()));
	const SkyShellReadResult skyRead = readSkyShell(skyR);
	REQUIRE(skyRead.ok());
	CHECK(skyRead.record->shell.outer == Catch::Approx(10.0f));
	CHECK(skyRead.record->shell.cloudOpacity == Catch::Approx(0.7f));
	CHECK(skyRead.record->skyCubemap == "env/day_sky.ktx2");
	REQUIRE(skyRead.record->embeddedSky.has_value());
	CHECK(skyRead.record->embeddedSky->size == 2u);
	CHECK(skyRead.record->embeddedSky->faces[0][0].b == Catch::Approx(0.9f));

	Lotte::Texture skyTex = uploadCubemapTextureArray(factory, *skyRead.record->embeddedSky);
	CHECK(skyTex.id() != 0u);

	const auto ops = recordedOps(commands);
	bool sawBuffer = false;
	bool sawTex3D = false;
	bool sawTexArray = false;
	for (const Kld::GfxOp& op : ops) {
		if (op.opcode == Kld::Opcode::CreateBufferObject
			&& op.opt.opCreateBufferObject.id == probeBuf.id()
			&& op.opt.opCreateBufferObject.size == packedProbes.size() * sizeof(glm::fvec4)) {
			sawBuffer = true;
		}
		if (op.opcode == Kld::Opcode::CreateTexture3D
			&& op.opt.opCreateTexture3D.id == fogTex.id()
			&& op.opt.opCreateTexture3D.width == 4u
			&& op.opt.opCreateTexture3D.height == 4u
			&& op.opt.opCreateTexture3D.depth == 4u) {
			sawTex3D = true;
		}
		if (op.opcode == Kld::Opcode::CreateTexture2DArray
			&& op.opt.opCreateTexture2DArray.id == skyTex.id()
			&& op.opt.opCreateTexture2DArray.layers == 6u
			&& op.opt.opCreateTexture2DArray.width == 2u) {
			sawTexArray = true;
		}
	}
	CHECK(sawBuffer);
	CHECK(sawTex3D);
	CHECK(sawTexArray);

	// Truncation checks
	auto shortProbe = probeW.getBuffer();
	shortProbe.resize(12u);
	Euph::Io::MemoryDevice dShortProbe(Elv::Io::Mode::READ, std::move(shortProbe));
	CHECK(readProbeGrid(dShortProbe).status == Lotte::Asset::RecordStatus::Truncated);

	auto shortFog = fogW.getBuffer();
	shortFog.resize(12u);
	Euph::Io::MemoryDevice dShortFog(Elv::Io::Mode::READ, std::move(shortFog));
	CHECK(readFogVolumeScene(dShortFog).status == Lotte::Asset::RecordStatus::Truncated);

	auto shortSky = skyW.getBuffer();
	shortSky.resize(12u);
	Euph::Io::MemoryDevice dShortSky(Elv::Io::Mode::READ, std::move(shortSky));
	CHECK(readSkyShell(dShortSky).status == Lotte::Asset::RecordStatus::Truncated);
}
