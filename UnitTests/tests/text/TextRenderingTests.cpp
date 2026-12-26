/**
 * @file TextRenderingTests.cpp
 * @brief CPU tests for the font repository, lazy glyph atlas and text renderer.
 *
 * The atlas and renderer only record Kaldi commands, so these tests inspect the
 * command buffer like `WriteableTexture2DTests` does: no device or GPU is needed to
 * verify packing, UVs, vertex parameters, run splitting and uploads.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Euphemy/Io/EuphMemoryDevice.hpp>
#include <Euphemy/Media/Image/EuphPNG.hpp>
#include <Euphemy/Media/Image/EuphPixelFormat.hpp>
#include <Lotte/GFX/LteClipSpaceConventions.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/Text/LteBidi.hpp>
#include <Lotte/Text/LteFontAtlas.hpp>
#include <Lotte/Text/LteFontRepository.hpp>
#include <Lotte/Text/LteShaping.hpp>
#include <Lotte/Text/LteTextLayout.hpp>
#include <Lotte/Text/LteTextRenderer.hpp>
#include <Lotte/Text/LteWordBreak.hpp>
#include <cstddef>
#include <cstdint>
#include <glm/vec2.hpp>
#include <harfbuzz/hb-ot.h>
#include <harfbuzz/hb.h>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using Lotte::Text::DistanceType;
using Lotte::Text::FontStyle;
using Lotte::Text::FontWeight;
using Lotte::Text::PreprocessedFontFace;
using Lotte::Text::SDFType;
using Lotte::Text::StoredCharacter;

/** @brief Copies the dispatcher's write buffer (what the next submit would see). */
std::vector<Kld::GfxOp> writeOps(Lotte::CommandBuffer& dispatcher)
{
	std::vector<Kld::GfxOp> ops;
	dispatcher.getCommandBuffer().onWriteBuffer(
		[&ops](const auto& vec) { ops.assign(vec.begin(), vec.end()); });
	return ops;
}

/** @brief Collects the index offsets of recorded indexed triangle draws (in bytes). */
std::vector<std::uint32_t> drawIndexOffsets(Lotte::CommandBuffer& dispatcher)
{
	std::vector<std::uint32_t> offsets;
	for (const Kld::GfxOp& op : writeOps(dispatcher)) {
		if (op.opcode == Kld::Opcode::DrawIndexedTriangles) {
			offsets.push_back(op.opt.opDrawIndexedTriangles.indexOffset);
		}
	}
	return offsets;
}

/** @brief Counts how many recorded commands use @p opcode. */
std::size_t countOps(Lotte::CommandBuffer& dispatcher, Kld::Opcode opcode)
{
	std::size_t count = 0;
	for (const Kld::GfxOp& op : writeOps(dispatcher)) {
		if (op.opcode == opcode) {
			++count;
		}
	}
	return count;
}

/** @brief Encodes a uniform @p size x @p size RGBA8 tile as PNG. */
std::vector<std::byte> makeSdfPayload(unsigned size, std::uint8_t red, std::uint8_t green,
									  std::uint8_t blue, std::uint8_t alpha = 255)
{
	using namespace Euph::Media::Image;
	DecodeTarget target;
	target.setFormat(Format::RGBA8U);
	Frame& frame = target.addFrame(size, size);
	const std::span<PixelRGBA_U8> pixels = frame.asDataSpan<PixelRGBA_U8>();
	for (PixelRGBA_U8& pixel : pixels) {
		pixel.r = red;
		pixel.g = green;
		pixel.b = blue;
		pixel.a = alpha;
	}
	Euph::Io::MemoryDevice device(Elv::Io::Mode::READ_WRITE);
	PNG::encode(device, target, 0.0f);
	REQUIRE(device.size() > 0);
	REQUIRE(device.seek(0, Elv::Io::SeekOrigin::SET) == 0);
	std::vector<std::byte> bytes(device.size());
	REQUIRE(device.read(bytes.data(), 1, bytes.size()) == bytes.size());
	return bytes;
}

/** @brief Creates a small synthetic face with one shared PNG payload per glyph. */
std::shared_ptr<PreprocessedFontFace> makeFace(const std::string& family, SDFType type = SDFType::SDF)
{
	auto face = std::make_shared<PreprocessedFontFace>();
	face->familyName = family;
	face->type = type;
	face->distType = DistanceType::Manhattan;
	face->bitmapSize = 8;
	face->bitmapLogicalSize = 16;
	face->bitmapPadding = 2;
	face->ascender = 14.0f;
	face->descender = -2.0f;
	face->faceHeight = 16.0f;
	face->maxAdvance = 9.0f;
	face->unitsPerEm = 1000;
	face->distanceRangeX = 2.0f;
	face->distanceRangeY = 2.0f;
	return face;
}

/** @brief Adds a drawable 8x8 glyph with the given payload. */
void addGlyph(PreprocessedFontFace& face, char32_t codePoint, const std::vector<std::byte>& payload)
{
	StoredCharacter glyph;
	glyph.valid = true;
	glyph.width = 8;
	glyph.height = 8;
	glyph.bearingX = 1;
	glyph.bearingY = 8;
	glyph.metricWidth = 8.0f;
	glyph.metricHeight = 8.0f;
	glyph.horiBearingX = 1.0f;
	glyph.horiBearingY = 8.0f;
	glyph.horiAdvance = 9.0f;
	glyph.advanceX = 9.0f;
	glyph.sdf = payload;
	face.glyphs[static_cast<std::uint32_t>(codePoint)] = std::move(glyph);
}

/** @brief Finds the uploaded text vertex buffer and its element count. */
const Lotte::Text::TextGuiVertex* uploadedTextVertices(Lotte::CommandBuffer& dispatcher,
													   std::size_t& vertexCount)
{
	vertexCount = 0;
	Kld::HandleId vertexBuffer = 0;
	const void* data = nullptr;
	std::uint32_t byteSize = 0;
	const std::vector<Kld::GfxOp> ops = writeOps(dispatcher);
	for (const Kld::GfxOp& op : ops) {
		if (op.opcode != Kld::Opcode::CreateBufferObject ||
			op.opt.opCreateBufferObject.policy != Kld::BUFFER_USAGE_VERTEX) {
			continue;
		}
		vertexBuffer = op.opt.opCreateBufferObject.id;
		data = op.opt.opCreateBufferObject.data;
		byteSize = op.opt.opCreateBufferObject.size;
	}
	if (vertexBuffer == 0 || data == nullptr) {
		return nullptr;
	}
	// Later frames update the same buffer instead of recreating it.
	for (const Kld::GfxOp& op : ops) {
		if (op.opcode == Kld::Opcode::UpdateBufferObject &&
			op.opt.opUpdateBufferObject.id == vertexBuffer &&
			op.opt.opUpdateBufferObject.offset == 0) {
			data = op.opt.opUpdateBufferObject.data;
			byteSize = op.opt.opUpdateBufferObject.size;
		}
	}
	if (data == nullptr || byteSize < sizeof(Lotte::Text::TextGuiVertex)) {
		return nullptr;
	}
	vertexCount = byteSize / sizeof(Lotte::Text::TextGuiVertex);
	return static_cast<const Lotte::Text::TextGuiVertex*>(data);
}

} // namespace

TEST_CASE("The font repository resolves families, styles and lazily created atlases",
		  "[text][repository]")
{
	Lotte::CommandBuffer dispatcher;
	Lotte::Gfx::ResourceFactory factory(dispatcher);
	Lotte::Text::FontRepository repository(factory);

	const auto regular = makeFace("Alpha");
	const auto bold = makeFace("Alpha Bold");
	const auto spaced = makeFace("Space Face");
	repository.addFace("Alpha", regular);
	repository.addFace("Alpha Bold", "Alpha", bold, FontStyle{ true, false });
	repository.addFace(spaced);

	CHECK(repository.faceCount() == 3);
	CHECK(repository.faceFor("alpha", false) == regular.get());
	CHECK(repository.faceFor("ALPHA", true) == bold.get());
	CHECK(repository.faceFor("alpha", FontWeight::Normal) == regular.get());
	CHECK(repository.faceFor("alpha", FontWeight::Bold) == bold.get());
	CHECK(repository.faceFor("alpha", FontWeight::SemiBold) == bold.get());
	CHECK(repository.faceFor("alpha", FontWeight::Medium) == regular.get());
	CHECK(repository.weightForFace(regular.get()) == FontWeight::Normal);
	CHECK(repository.weightForFace(bold.get()) == FontWeight::Bold);
	CHECK(FontStyle{}.effectiveWeight() == FontWeight::Normal);
	CHECK(FontStyle{ true, false }.effectiveWeight() == FontWeight::Bold);
	CHECK(FontStyle{ false, false, FontWeight::Light }.effectiveWeight() == FontWeight::Light);
	// MML strips whitespace inside a tag; the repository matches that.
	CHECK(repository.faceFor("spaceface") == spaced.get());
	CHECK(repository.faceFor(" SPACE  FACE ") == spaced.get());
	CHECK(repository.isBoldVariant(bold.get()));
	CHECK_FALSE(repository.isBoldVariant(regular.get()));
	// Unknown families fall back to the first registered face.
	CHECK(repository.faceFor("Unknown", false) == regular.get());
	CHECK(repository.defaultFaceId() == "Alpha");

	CHECK(repository.atlasCount() == 0);
	Lotte::Text::FontAtlas* atlas = repository.atlasFor(regular.get());
	REQUIRE(atlas != nullptr);
	CHECK(repository.atlasCount() == 1);
	// Creating the atlas is cheap: pages appear only when a glyph is stamped.
	CHECK(atlas->pageCount() == 0);
	CHECK(repository.atlasFor(regular.get()) == atlas);
	CHECK(repository.atlasForFamily("alpha", true) == repository.atlasFor(bold.get()));
	CHECK(repository.atlasFor("Alpha Bold") == repository.atlasFor(bold.get()));

	{
		const auto unregistered = makeFace("Other");
		CHECK_THROWS_AS(repository.atlasFor(unregistered.get()), std::invalid_argument);
	}
	CHECK_THROWS_AS(repository.setDefaultFaceId("missing"), std::invalid_argument);
}

TEST_CASE("The atlas shelf-packs pages, maps UVs and records uploads", "[text][atlas]")
{
	const std::vector<std::byte> payload = makeSdfPayload(8, 200, 200, 200);
	auto face = makeFace("AtlasFace");
	for (std::uint32_t index = 0; index < 10; ++index) {
		addGlyph(*face, char32_t(U'A' + index), payload);
	}

	Lotte::CommandBuffer dispatcher;
	Lotte::Gfx::ResourceFactory factory(dispatcher);
	Lotte::Text::FontAtlasSettings settings;
	settings.pageWidth = 32;
	settings.pageHeight = 32;
	settings.gutter = 1;
	settings.maxPages = 0;
	Lotte::Text::FontAtlas atlas(factory, face, settings);

	CHECK(atlas.tileSize() == 8);
	CHECK(atlas.pageCount() == 0);
	REQUIRE(atlas.ensureGlyph(U'A'));
	CHECK(atlas.pageCount() == 1);
	CHECK(atlas.pageTexture(0) != 0);
	CHECK(countOps(dispatcher, Kld::Opcode::CreateTexture2D) == 1);

	const Lotte::Text::FontAtlasGlyph* first = atlas.findGlyph(U'A');
	REQUIRE(first != nullptr);
	CHECK(first->page == 0);
	CHECK(first->x == 1); // gutter
	CHECK(first->y == 1);
	glm::fvec2 uv0(0.0f);
	glm::fvec2 uv1(0.0f);
	REQUIRE(atlas.mapGlyph(U'A', uv0, uv1));
	CHECK(uv0.x == Catch::Approx(1.0f / 32.0f));
	CHECK(uv0.y == Catch::Approx(1.0f / 32.0f));
	CHECK(uv1.x == Catch::Approx(9.0f / 32.0f));
	CHECK(uv1.y == Catch::Approx(9.0f / 32.0f));

	REQUIRE(atlas.ensureGlyph(U'B'));
	const Lotte::Text::FontAtlasGlyph* second = atlas.findGlyph(U'B');
	REQUIRE(second != nullptr);
	CHECK(second->page == 0);
	CHECK(second->x == 11); // 8 tile + 2 gutter
	CHECK(second->y == 1);

	CHECK_FALSE(atlas.ensureGlyph(0x1F600));
	CHECK_FALSE(atlas.ensureGlyph(0x1F600));
	CHECK(atlas.findGlyph(0x1F600) == nullptr);

	// 3x3 cells per page; the tenth glyph opens a second page.
	for (std::uint32_t index = 0; index < 10; ++index) {
		REQUIRE(atlas.ensureGlyph(char32_t(U'A' + index)));
	}
	CHECK(atlas.glyphCount() == 10);
	CHECK(atlas.pageCount() == 2);
	CHECK(atlas.pageTexture(0) != 0);
	CHECK(atlas.pageTexture(1) != 0);
	CHECK(atlas.pageTexture(0) != atlas.pageTexture(1));
	const Lotte::Gfx::WriteableTexture2D* surface = atlas.pageSurface(0);
	REQUIRE(surface != nullptr);
	CHECK(surface->width() == 32);
	CHECK(surface->height() == 32);
	CHECK(surface->pixels() != nullptr);
	CHECK(atlas.pageSurface(2) == nullptr);
	REQUIRE(atlas.mapGlyph(U'A', uv0, uv1));
	CHECK(atlas.pageForGlyph(U'A') == 0);
	const Lotte::Text::FontAtlasGlyph* spill = atlas.findGlyph(char32_t(U'A' + 9));
	REQUIRE(spill != nullptr);
	CHECK(spill->page == 1);

	const std::size_t uploadsBefore = countOps(dispatcher, Kld::Opcode::UpdateTexture2D);
	CHECK(atlas.recordUpdates());
	CHECK(countOps(dispatcher, Kld::Opcode::UpdateTexture2D) > uploadsBefore);
	// A second call has no dirty pages left.
	const std::size_t uploadsAfter = countOps(dispatcher, Kld::Opcode::UpdateTexture2D);
	CHECK_FALSE(atlas.recordUpdates());
	CHECK(countOps(dispatcher, Kld::Opcode::UpdateTexture2D) == uploadsAfter);
}

TEST_CASE("ensureGlyphs only loads the glyphs that belong to its face", "[text][atlas]")
{
	const std::vector<std::byte> payload = makeSdfPayload(8, 128, 128, 128);
	auto firstFace = makeFace("First");
	auto secondFace = makeFace("Second");
	addGlyph(*firstFace, U'A', payload);
	addGlyph(*secondFace, U'B', payload);

	Lotte::CommandBuffer dispatcher;
	Lotte::Gfx::ResourceFactory factory(dispatcher);
	Lotte::Text::FontAtlasSettings settings;
	settings.pageWidth = 32;
	settings.pageHeight = 32;
	Lotte::Text::FontAtlas atlas(factory, firstFace, settings);

	Lotte::Text::TextLayout layout;
	layout.faces = { firstFace.get(), secondFace.get() };
	Lotte::Text::PlacedGlyph placed;
	placed.codePoint = U'A';
	placed.faceIndex = 0;
	layout.glyphs.push_back(placed);
	placed.codePoint = U'B';
	placed.faceIndex = 1;
	layout.glyphs.push_back(placed);

	CHECK(atlas.ensureGlyphs(layout) == 1);
	CHECK(atlas.findGlyph(U'A') != nullptr);
	CHECK(atlas.findGlyph(U'B') == nullptr);
	CHECK(atlas.ensureGlyphs(layout) == 0);
}

TEST_CASE("The text renderer emits SDF vertices, colours, bold and decorations",
		  "[text][renderer]")
{
	const std::vector<std::byte> payload = makeSdfPayload(8, 220, 220, 220);
	auto face = makeFace("RenderFace");
	addGlyph(*face, U'A', payload);
	addGlyph(*face, U'B', payload);

	Lotte::CommandBuffer dispatcher;
	Lotte::Gfx::ResourceFactory factory(dispatcher);
	Lotte::Text::FontRepository repository(factory);
	repository.addFace("RenderFace", face);

	Lotte::Text::TextRendererSettings rendererSettings;
	rendererSettings.viewportWidth = 640;
	rendererSettings.viewportHeight = 480;
	rendererSettings.clipSpaceYAxis = Kld::ClipSpaceYAxis::Down;
	Lotte::Text::TextRenderer renderer(factory, repository, rendererSettings);

	// The expectations below are derived from the renderer's own tuning constants, so a
	// future change to the weight model updates one default instead of five literals.
	const struct WeightModel {
		float bold = Lotte::Text::TextRendererSettings{}.boldStrength;
		float biasFraction = Lotte::Text::TextRendererSettings{}.weightBias;
		float bias = biasFraction * 14.0f; // the run below is exactly one em of 14 px
	} weightModel;

	Lotte::Text::TextAttributes attributes;
	attributes.familyName = "RenderFace";
	attributes.size = 14.0f; // em = L - P = 14, so the run scale is 1
	attributes.colour = glm::fvec4(1.0f, 0.5f, 0.25f, 1.0f);
	attributes.underline = true;

	Lotte::Text::TextLayoutOptions options;
	options.origin = glm::fvec2(10.0f, 20.0f);
	auto lookup = [&repository](const std::string& family, Lotte::Text::FontWeight weight) {
		return repository.faceFor(family, weight);
	};
	const Lotte::Text::TextLayout layout =
		Lotte::Text::layoutRuns({ Lotte::Text::TextRun{ U"AB", attributes } }, lookup, options);
	REQUIRE(layout.glyphs.size() == 2);
	REQUIRE(layout.lines.size() == 1);
	REQUIRE(layout.faces.size() == 1);

	CHECK(renderer.prepare(layout));
	renderer.beginFrame();
	CHECK(renderer.render(layout) == 2);
	CHECK(renderer.queuedRunCount() == 2); // one atlas page + the white decoration texture
	renderer.flush();

	std::size_t vertexCount = 0;
	const Lotte::Text::TextGuiVertex* vertices = uploadedTextVertices(dispatcher, vertexCount);
	REQUIRE(vertices != nullptr);
	REQUIRE(vertexCount == 12); // two glyph quads and one decoration quad

	const glm::fvec4 expectedParams{ 0.0f, 2.0f * (layout.glyphs[0].size.x / 8.0f),
									 2.0f * (layout.glyphs[0].size.y / 8.0f), 0.0f };
	CHECK(vertices[0].params.x == Catch::Approx(0.0f));
	CHECK(vertices[0].params.y == Catch::Approx(expectedParams.y));
	CHECK(vertices[0].params.z == Catch::Approx(expectedParams.z));
	// A regular run carries only the constant bias: the contour is thinned slightly
	// rather than left at the raw 0.5 threshold (see `TextRendererSettings::weightBias`).
	CHECK(vertices[0].params.w == Catch::Approx(weightModel.bias));
	CHECK(vertices[0].colour == attributes.colour);

	const Lotte::Gfx::ClipSpaceConventions conventions =
		Lotte::Gfx::ClipSpaceConventions::fromYAxis(Kld::ClipSpaceYAxis::Down);
	const glm::fvec2 expectedPosition = conventions.pixelToClip(
		layout.glyphs[0].position, glm::fvec2(640.0f, 480.0f));
	CHECK(vertices[0].position.x == Catch::Approx(expectedPosition.x));
	CHECK(vertices[0].position.y == Catch::Approx(expectedPosition.y));

	// The decoration quad follows the two glyph quads and carries 0..1 UVs so the
	// shader can anti-alias its edges from screen-space derivatives.
	CHECK(vertices[8].params.x == Catch::Approx(3.0f));
	CHECK(vertices[8].uv == glm::fvec2(0.0f, 0.0f));
	CHECK(vertices[9].uv == glm::fvec2(1.0f, 0.0f));
	CHECK(vertices[10].uv == glm::fvec2(0.0f, 1.0f));
	CHECK(vertices[11].uv == glm::fvec2(1.0f, 1.0f));
	CHECK(vertices[8].colour == attributes.colour);

	CHECK(countOps(dispatcher, Kld::Opcode::BindTexture) == 2);
	CHECK(countOps(dispatcher, Kld::Opcode::DrawIndexedTriangles) == 2);
	const std::vector<std::uint32_t> offsets = drawIndexOffsets(dispatcher);
	REQUIRE(offsets.size() == 2);
	// Two glyph quads * 6 indices, converted to a byte offset for Kaldi.
	CHECK(offsets[0] == 0);
	CHECK(offsets[1] == 2u * 6u * std::uint32_t(sizeof(std::uint32_t)));

	// Bold is a per-vertex weight shift. The historical boolean bold request still
	// maps to 700, i.e. one `boldStrength` step of the em on a regular 400 face, on
	// top of the constant bias.
	Lotte::Text::TextAttributes boldAttributes = attributes;
	boldAttributes.bold = true;
	boldAttributes.underline = false;
	const Lotte::Text::TextLayout boldLayout =
		Lotte::Text::layoutRuns({ Lotte::Text::TextRun{ U"A", boldAttributes } }, lookup, options);
	CHECK_FALSE(renderer.prepare(boldLayout)); // already cached from the first layout
	renderer.beginFrame();
	REQUIRE(renderer.render(boldLayout) == 1);
	renderer.flush();
	const Lotte::Text::TextGuiVertex* boldVertices = uploadedTextVertices(dispatcher, vertexCount);
	REQUIRE(boldVertices != nullptr);
	REQUIRE(vertexCount == 4);
	CHECK(boldVertices[0].params.w == Catch::Approx(14.0f * (weightModel.bold + weightModel.biasFraction)));

	// A weight between normal and bold scales that dilation proportionally.
	Lotte::Text::TextAttributes semiBoldAttributes = attributes;
	semiBoldAttributes.bold = false;
	semiBoldAttributes.underline = false;
	semiBoldAttributes.weight = Lotte::Text::FontWeight::SemiBold;
	const Lotte::Text::TextLayout semiBoldLayout = Lotte::Text::layoutRuns(
		{ Lotte::Text::TextRun{ U"A", semiBoldAttributes } }, lookup, options);
	CHECK_FALSE(renderer.prepare(semiBoldLayout));
	renderer.beginFrame();
	REQUIRE(renderer.render(semiBoldLayout) == 1);
	renderer.flush();
	const Lotte::Text::TextGuiVertex* semiBoldVertices =
		uploadedTextVertices(dispatcher, vertexCount);
	REQUIRE(semiBoldVertices != nullptr);
	REQUIRE(vertexCount == 4);
	CHECK(semiBoldVertices[0].params.w ==
		  Catch::Approx(14.0f * (weightModel.bold * (200.0f / 300.0f) + weightModel.biasFraction)));

	// Lighter weights shift the threshold the other way.
	Lotte::Text::TextAttributes lightAttributes = attributes;
	lightAttributes.bold = false;
	lightAttributes.underline = false;
	lightAttributes.weight = Lotte::Text::FontWeight::Light;
	const Lotte::Text::TextLayout lightLayout = Lotte::Text::layoutRuns(
		{ Lotte::Text::TextRun{ U"A", lightAttributes } }, lookup, options);
	CHECK_FALSE(renderer.prepare(lightLayout));
	renderer.beginFrame();
	REQUIRE(renderer.render(lightLayout) == 1);
	renderer.flush();
	const Lotte::Text::TextGuiVertex* lightVertices =
		uploadedTextVertices(dispatcher, vertexCount);
	REQUIRE(lightVertices != nullptr);
	REQUIRE(vertexCount == 4);
	CHECK(lightVertices[0].params.w ==
		  Catch::Approx(14.0f * (weightModel.bold * (-100.0f / 300.0f) + weightModel.biasFraction)));

	// A real bold face must not be dilated a second time by the shader.
	auto boldFace = makeFace("RenderFace Bold");
	addGlyph(*boldFace, U'A', payload);
	repository.addFace("RenderFace Bold", "RenderFace", boldFace, FontStyle{ true, false });
	const Lotte::Text::TextLayout realBoldLayout =
		Lotte::Text::layoutRuns({ Lotte::Text::TextRun{ U"A", boldAttributes } }, lookup, options);
	REQUIRE(realBoldLayout.faces.size() == 1);
	CHECK(realBoldLayout.faces.front() == boldFace.get());
	CHECK(realBoldLayout.styles.front().bold);
	CHECK(renderer.prepare(realBoldLayout));
	renderer.beginFrame();
	REQUIRE(renderer.render(realBoldLayout) == 1);
	renderer.flush();
	const Lotte::Text::TextGuiVertex* realBoldVertices =
		uploadedTextVertices(dispatcher, vertexCount);
	REQUIRE(realBoldVertices != nullptr);
	REQUIRE(vertexCount == 4);
	CHECK(realBoldVertices[0].params.w == Catch::Approx(weightModel.bias));
}

TEST_CASE("An MSDF face selects the median mode and pages split the draw runs", "[text][renderer]")
{
	const std::vector<std::byte> payload = makeSdfPayload(8, 200, 100, 50);
	auto face = makeFace("MsdfFace", SDFType::MSDF);
	for (std::uint32_t index = 0; index < 10; ++index) {
		addGlyph(*face, char32_t(U'A' + index), payload);
	}

	Lotte::CommandBuffer dispatcher;
	Lotte::Gfx::ResourceFactory factory(dispatcher);
	Lotte::Text::FontAtlasSettings atlasSettings;
	atlasSettings.pageWidth = 32;
	atlasSettings.pageHeight = 32;
	Lotte::Text::FontRepository repository(factory, atlasSettings);
	repository.addFace("MsdfFace", face);

	Lotte::Text::TextRendererSettings rendererSettings;
	rendererSettings.viewportWidth = 640;
	rendererSettings.viewportHeight = 480;
	rendererSettings.clipSpaceYAxis = Kld::ClipSpaceYAxis::Down;
	Lotte::Text::TextRenderer renderer(factory, repository, rendererSettings);

	Lotte::Text::TextAttributes attributes;
	attributes.familyName = "MsdfFace";
	attributes.size = 14.0f;
	auto lookup = [&repository](const std::string& family, Lotte::Text::FontWeight weight) {
		return repository.faceFor(family, weight);
	};
	const Lotte::Text::TextLayout layout = Lotte::Text::layoutRuns(
		{ Lotte::Text::TextRun{ U"ABCDEFGHIJ", attributes } }, lookup);
	REQUIRE(layout.glyphs.size() == 10);

	CHECK(renderer.prepare(layout));
	renderer.beginFrame();
	CHECK(renderer.render(layout) == 10);
	// Nine cells fit on a 32x32 page; the tenth starts page 2.
	CHECK(renderer.queuedRunCount() == 2);
	renderer.flush();
	CHECK(countOps(dispatcher, Kld::Opcode::BindTexture) == 2);
	CHECK(countOps(dispatcher, Kld::Opcode::DrawIndexedTriangles) == 2);
	const std::vector<std::uint32_t> offsets = drawIndexOffsets(dispatcher);
	REQUIRE(offsets.size() == 2);
	// Nine glyphs on the first page => 54 indices before the second run.
	CHECK(offsets[0] == 0);
	CHECK(offsets[1] == 9u * 6u * std::uint32_t(sizeof(std::uint32_t)));

	std::size_t vertexCount = 0;
	const Lotte::Text::TextGuiVertex* vertices = uploadedTextVertices(dispatcher, vertexCount);
	REQUIRE(vertices != nullptr);
	REQUIRE(vertexCount == 40);
	CHECK(vertices[0].params.x == Catch::Approx(1.0f)); // MSDF median
	CHECK(vertices[4].params.x == Catch::Approx(1.0f));
}

TEST_CASE("Decorations cover only their own run", "[text][layout]")
{
	using namespace Lotte::Text;

	auto face = makeFace("DecorationFace");
	const std::vector<std::byte> empty;
	addGlyph(*face, U'A', empty);
	addGlyph(*face, U'B', empty);
	addGlyph(*face, U'C', empty);
	StoredCharacter space;
	space.valid = true;
	space.horiAdvance = 9.0f;
	space.advanceX = 9.0f;
	face->glyphs[static_cast<std::uint32_t>(U' ')] = space;

	TextAttributes regular;
	regular.size = 14.0f;
	TextAttributes underline = regular;
	underline.underline = true;
	TextAttributes strike = regular;
	strike.strikethrough = true;

	const TextRunList runs = {
		TextRun{ U"A", regular },
		TextRun{ U"B", underline },
		TextRun{ U"C", strike }
	};
	TextLayoutOptions options;
	options.origin = glm::fvec2(10.0f, 20.0f);
	auto lookup = [&face](const std::string&, bool) { return face.get(); };
	const TextLayout layout = layoutRuns(runs, lookup, options);

	REQUIRE(layout.glyphs.size() == 3);
	REQUIRE(layout.lines.size() == 2);
	// The underline starts after "A" (10 + 9) and ends after "B"; the strike
	// starts after "B" and ends after "C".
	CHECK(layout.lines[0].from.x == Catch::Approx(19.0f));
	CHECK(layout.lines[0].to.x == Catch::Approx(28.0f));
	CHECK(layout.lines[1].from.x == Catch::Approx(28.0f));
	CHECK(layout.lines[1].to.x == Catch::Approx(37.0f));
	REQUIRE(layout.lines[0].styleIndex < layout.styles.size());
	REQUIRE(layout.lines[1].styleIndex < layout.styles.size());
	CHECK(layout.styles[layout.lines[0].styleIndex].underline);
	CHECK_FALSE(layout.styles[layout.lines[0].styleIndex].strikethrough);
	CHECK(layout.styles[layout.lines[1].styleIndex].strikethrough);
	CHECK_FALSE(layout.styles[layout.lines[1].styleIndex].underline);

	// Extra word spacing is applied after the space advance, not as a glyph tweak.
	TextLayoutOptions spacedOptions = options;
	spacedOptions.wordSpacing = 3.0f;
	const TextLayout spaced = layoutRuns({ TextRun{ U"A B", regular } }, lookup, spacedOptions);
	CHECK(spaced.endOffset.x == Catch::Approx(10.0f + 9.0f + 9.0f + 3.0f + 9.0f));
}

TEST_CASE("One layout can mix faces and atlas pages", "[text][renderer]")
{
	using namespace Lotte::Text;

	const std::vector<std::byte> payloadA = makeSdfPayload(8, 200, 200, 200);
	const std::vector<std::byte> payloadB = makeSdfPayload(8, 50, 120, 200);
	auto faceA = makeFace("Family A");
	auto faceB = makeFace("Family B");
	addGlyph(*faceA, U'A', payloadA);
	addGlyph(*faceB, U'B', payloadB);

	Lotte::CommandBuffer dispatcher;
	Lotte::Gfx::ResourceFactory factory(dispatcher);
	Lotte::Text::FontRepository repository(factory);
	repository.addFace(faceA);
	repository.addFace(faceB);

	Lotte::Text::TextRendererSettings settings;
	settings.viewportWidth = 640;
	settings.viewportHeight = 480;
	settings.clipSpaceYAxis = Kld::ClipSpaceYAxis::Down;
	Lotte::Text::TextRenderer renderer(factory, repository, settings);

	Lotte::Text::TextAttributes attributesA;
	attributesA.familyName = "Family A";
	attributesA.size = 14.0f;
	Lotte::Text::TextAttributes attributesB = attributesA;
	attributesB.familyName = "Family B";
	attributesB.colour = glm::fvec4(0.25f, 0.5f, 1.0f, 1.0f);

	auto lookup = [&repository](const std::string& family, Lotte::Text::FontWeight weight) {
		return repository.faceFor(family, weight);
	};
	const Lotte::Text::TextLayout layout = Lotte::Text::layoutRuns(
		{ Lotte::Text::TextRun{ U"A", attributesA },
		  Lotte::Text::TextRun{ U"B", attributesB } },
		lookup);
	REQUIRE(layout.glyphs.size() == 2);
	REQUIRE(layout.faces.size() == 2);
	CHECK(layout.glyphs[0].faceIndex != layout.glyphs[1].faceIndex);

	CHECK(renderer.prepare(layout));
	renderer.beginFrame();
	CHECK(renderer.render(layout) == 2);
	CHECK(renderer.queuedRunCount() == 2); // one page per face
	renderer.flush();
	CHECK(countOps(dispatcher, Kld::Opcode::BindTexture) == 2);
	CHECK(countOps(dispatcher, Kld::Opcode::DrawIndexedTriangles) == 2);
	const std::vector<std::uint32_t> offsets = drawIndexOffsets(dispatcher);
	REQUIRE(offsets.size() == 2);
	CHECK(offsets[0] == 0);
	CHECK(offsets[1] == 6u * std::uint32_t(sizeof(std::uint32_t))); // one glyph per face

	std::size_t vertexCount = 0;
	const Lotte::Text::TextGuiVertex* vertices = uploadedTextVertices(dispatcher, vertexCount);
	REQUIRE(vertices != nullptr);
	REQUIRE(vertexCount == 8);
	CHECK(vertices[0].colour == attributesA.colour);
	CHECK(vertices[4].colour == attributesB.colour);
}

TEST_CASE("Kerning crosses style-only run boundaries and resets on newlines", "[text][layout]")
{
	using namespace Lotte::Text;
	const std::vector<std::byte> payload = makeSdfPayload(8, 200, 200, 200);
	auto face = makeFace("KerningFace");
	addGlyph(*face, U'A', payload);
	addGlyph(*face, U'B', payload);
	face->kerning[U'A'][std::uint32_t(U'B')] = glm::fvec2(-1.0f, 0.0f);

	TextAttributes base;
	base.familyName = "KerningFace";
	base.size = 14.0f;
	TextAttributes coloured = base;
	coloured.colour = glm::fvec4(1.0f, 0.0f, 0.0f, 1.0f);
	TextLayoutOptions options;
	options.origin = glm::fvec2(10.0f, 20.0f);
	auto lookup = [&face](const std::string&, FontWeight) { return face.get(); };
	const TextLayout layout = layoutRuns(
		{ TextRun { U"A", base }, TextRun { U"B", coloured } }, lookup, options);
	REQUIRE(layout.glyphs.size() == 2);
	// A at 10, advance 9, kerning -1, then B at 18 with the same 1-8/6 bearing.
	CHECK(layout.glyphs[1].position.x == Catch::Approx(10.0f + 9.0f - 1.0f + 1.0f - 8.0f / 6.0f));
	CHECK(layout.endOffset.x == Catch::Approx(27.0f));

	const TextLayout newline = layoutRuns(
		{ TextRun { U"A\nB", base } }, lookup, options);
	REQUIRE(newline.glyphs.size() == 2);
	// Newline resets the kerning pair, so B starts at the line origin.
	CHECK(newline.glyphs[1].position.x == Catch::Approx(10.0f + 1.0f - 8.0f / 6.0f));
}

TEST_CASE("Width wrapping breaks at spaces and resets each line", "[text][layout]")
{
	using namespace Lotte::Text;
	const std::vector<std::byte> payload = makeSdfPayload(8, 200, 200, 200);
	auto face = makeFace("WrapFace");
	addGlyph(*face, U'A', payload);
	addGlyph(*face, U' ', payload);
	TextAttributes attributes;
	attributes.familyName = "WrapFace";
	attributes.size = 14.0f;
	TextLayoutOptions options;
	options.origin = glm::fvec2(10.0f, 20.0f);
	options.maxWidth = 20.0f;
	auto lookup = [&face](const std::string&, FontWeight) { return face.get(); };
	const TextLayout layout = layoutRuns({ TextRun { U"A A", attributes } }, lookup, options);
	REQUIRE(layout.glyphs.size() == 3);
	CHECK(layout.glyphs[0].position.y == Catch::Approx(20.0f - 8.0f - 8.0f / 6.0f));
	CHECK(layout.glyphs[2].position.y > layout.glyphs[0].position.y + 1.0f);
	CHECK(layout.glyphs[2].position.x == Catch::Approx(10.0f + 1.0f - 8.0f / 6.0f));
}

TEST_CASE("Ligature rules substitute the longest matching glyph sequence", "[text][layout]")
{
	using namespace Lotte::Text;
	const std::vector<std::byte> payload = makeSdfPayload(8, 200, 200, 200);
	auto face = makeFace("LigatureFace");
	addGlyph(*face, U'A', payload);
	addGlyph(*face, U'B', payload);
	addGlyph(*face, U'C', payload);
	LigatureRule rule;
	rule.sequence = U"AB";
	rule.replacement = U"C";
	face->ligatures.push_back(rule);
	TextAttributes attributes;
	attributes.familyName = "LigatureFace";
	attributes.size = 14.0f;
	auto lookup = [&face](const std::string&, FontWeight) { return face.get(); };
	const TextLayout layout = layoutRuns({ TextRun { U"AB", attributes } }, lookup);
	REQUIRE(layout.glyphs.size() == 1);
	CHECK(layout.glyphs[0].codePoint == U'C');
	// A rule whose replacement is not in the face is ignored.
	PreprocessedFontFace missing = *face;
	missing.ligatures.clear();
	LigatureRule missingRule;
	missingRule.sequence = U"AB";
	missingRule.replacement = U'\u2603';
	missing.ligatures.push_back(missingRule);
	auto missingLookup = [&missing](const std::string&, FontWeight) { return &missing; };
	const TextLayout fallback = layoutRuns({ TextRun { U"AB", attributes } }, missingLookup);
	CHECK(fallback.glyphs.size() == 2);
}

TEST_CASE("Bidi ordering reverses RTL runs inside a mixed paragraph", "[text][bidi]")
{
	CHECK(Lotte::Text::visualBidiText(U"abc \u05d0\u05d1\u05d2",
					  Lotte::Text::TextDirection::LeftToRight)
	      == U"abc \u05d2\u05d1\u05d0");
	CHECK(Lotte::Text::containsRightToLeft(U"\u05d0"));
	CHECK_FALSE(Lotte::Text::containsRightToLeft(U"abc"));
	const std::vector<std::uint8_t> levels = Lotte::Text::resolveBidiLevels(
		U"abc \u05d0", Lotte::Text::TextDirection::LeftToRight);
	REQUIRE(levels.size() == 5);
	CHECK(levels[0] == 0);
	CHECK(levels[4] == 1);

	// Numbers keep their left-to-right order in an LTR paragraph, and a Latin run inside
	// an RTL paragraph is moved as a block rather than letter-by-letter.
	CHECK(Lotte::Text::visualBidiText(U"abc 123", Lotte::Text::TextDirection::LeftToRight)
	      == U"abc 123");
	CHECK(Lotte::Text::visualBidiText(U"\u05d0\u05d1 abc",
					  Lotte::Text::TextDirection::RightToLeft)
	      == U"abc \u05d1\u05d0");
	const std::vector<Lotte::Text::BidiVisualRun> runs = Lotte::Text::resolveBidiRuns(
		U"\u05d0\u05d1", Lotte::Text::TextDirection::RightToLeft);
	REQUIRE(runs.size() == 1u);
	CHECK(runs[0].begin == 0u);
	CHECK(runs[0].end == 2u);
	CHECK(runs[0].rightToLeft());
}


TEST_CASE("SheenBidi resolves UAX#9 classes and explicit embeddings", "[text][bidi]")
{
	using Lotte::Text::BidiClass;
	using Lotte::Text::TextDirection;

	CHECK(Lotte::Text::bidiClassOf(U'a') == BidiClass::L);
	CHECK(Lotte::Text::bidiClassOf(U'\u05d0') == BidiClass::R);
	CHECK(Lotte::Text::bidiClassOf(U'\u0627') == BidiClass::AL);
	CHECK(Lotte::Text::bidiClassOf(U'1') == BidiClass::EN);
	CHECK(Lotte::Text::bidiClassOf(U'\u0661') == BidiClass::AN);
	CHECK(Lotte::Text::bidiClassOf(U'.') == BidiClass::CS);
	CHECK(Lotte::Text::bidiClassOf(U' ') == BidiClass::WS);
	CHECK(Lotte::Text::bidiClassOf(U'\u202a') == BidiClass::BN);

	// LRE in an RTL paragraph pushes the Latin run to the next even level (2) and PDF
	// returns to the paragraph level (1).
	const std::vector<std::uint8_t> levels = Lotte::Text::resolveBidiLevels(
		U"\u05d0\u202aabc\u202c\u05d1", TextDirection::RightToLeft);
	REQUIRE(levels.size() == 7);
	CHECK(levels[0] == 1);
	CHECK(levels[2] == 2);
	CHECK(levels[5] == 2);
	CHECK(levels[6] == 1);

	// An explicit RTL isolate inside LTR text keeps its contents at odd levels.
	const std::vector<std::uint8_t> isolated = Lotte::Text::resolveBidiLevels(
		U"a\u2067\u05d0\u2069b", TextDirection::LeftToRight);
	REQUIRE(isolated.size() == 5);
	CHECK(isolated[0] == 0);
	CHECK(isolated[2] == 1);
	CHECK(isolated[4] == 0);

	// Mixed paragraphs still produce visual runs in left-to-right order.
	const std::vector<Lotte::Text::BidiVisualRun> mixed = Lotte::Text::resolveBidiRuns(
		U"abc \u05d0\u05d1", TextDirection::LeftToRight);
	REQUIRE(mixed.size() >= 2u);
	bool sawLatin = false;
	bool sawHebrew = false;
	for (const Lotte::Text::BidiVisualRun& run : mixed) {
		if (run.begin == 0 && run.end == 4) sawLatin = true;
		if (run.begin == 4 && run.end == 6) sawHebrew = true;
	}
	CHECK(sawLatin);
	CHECK(sawHebrew);
}

TEST_CASE("libunibreak supplies UAX#29 word and UAX#14 line boundaries", "[text][wordbreak]")
{
	using namespace Lotte::Text;

	const std::vector<std::size_t> boundaries = wordBreakBoundaries(U"abc def");
	REQUIRE(boundaries.size() >= 2);
	CHECK(boundaries.front() == 3); // after "abc"
	CHECK(boundaries.back() == 7);

	CHECK(isLineBreakAllowed(U' ', U'c'));
	CHECK(isLineBreakAllowed(U'-', U'd'));
	CHECK(isLineBreakAllowed(U'\u4e00', U'\u4e8c'));
	CHECK_FALSE(isLineBreakAllowed(U'c', U'd'));

	const std::vector<bool> opportunities = lineBreakOpportunities(U"ab cd");
	REQUIRE(opportunities.size() == 5);
	CHECK_FALSE(opportunities[1]);
	CHECK(opportunities[2]); // after the space
	CHECK_FALSE(opportunities[4]);
}

TEST_CASE("The Unicode word classification comes from SheenBidi's categories", "[text][wordbreak]")
{
	using namespace Lotte::Text;
	CHECK(isWordCodePoint(U'п'));
	CHECK(isWordCodePoint(U'9'));
	CHECK(isWordCodePoint(U'\''));
	CHECK_FALSE(isWordCodePoint(U'\u2014'));
	CHECK(isIdeographic(U'\u4e00'));
	CHECK_FALSE(isIdeographic(U'\u3042'));
}

namespace {

/** @brief Reads a host TrueType/OpenType file into the OpenType tables a face stores. */
std::optional<Lotte::Text::PreprocessedFontFace> loadShapingFace(const char* path)
{
	hb_blob_t* blob = hb_blob_create_from_file_or_fail(path);
	if (blob == nullptr) {
		return std::nullopt;
	}
	hb_face_t* face = hb_face_create(blob, 0);
	hb_blob_destroy(blob);
	if (face == nullptr) {
		return std::nullopt;
	}
	Lotte::Text::PreprocessedFontFace result;
	result.familyName = "ShapingFixture";
	result.bitmapLogicalSize = 64;
	result.bitmapPadding = 8;
	result.bitmapSize = 16;
	result.ascender = 52.0f;
	result.descender = -8.0f;
	result.faceHeight = 60.0f;

	const char* const tags[] = { "cmap", "head", "hhea", "hmtx", "maxp", "OS/2",
								 "name", "post", "GSUB", "GPOS", "GDEF" };
	for (const char* tag : tags) {
		const hb_tag_t hbTag = HB_TAG(tag[0], tag[1], tag[2], tag[3]);
		hb_blob_t* table = hb_face_reference_table(face, hbTag);
		if (table == nullptr) {
			continue;
		}
		unsigned int length = 0;
		const char* data = hb_blob_get_data(table, &length);
		if (data != nullptr && length != 0) {
			const std::byte* begin = reinterpret_cast<const std::byte*>(data);
			result.openTypeTables.emplace(std::string(tag, 4),
										  std::vector<std::byte>(begin, begin + length));
		}
		hb_blob_destroy(table);
	}
	hb_face_destroy(face);
	if (!result.hasOpenTypeTables()) {
		return std::nullopt;
	}
	return result;
}

} // namespace

TEST_CASE("HarfBuzz shapes runs from stored OpenType tables and layout keeps glyph indices",
		  "[text][shaping]")
{
	using namespace Lotte::Text;

	std::optional<PreprocessedFontFace> fixture;
	for (const char* path : { "/usr/share/fonts/dejavu/DejaVuSans.ttf",
							  "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
							  "/usr/share/fonts/liberation-fonts/LiberationSans-Regular.ttf",
							  "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf" }) {
		fixture = loadShapingFace(path);
		if (fixture.has_value()) {
			break;
		}
	}
	if (!fixture.has_value()) {
		SKIP("no host TrueType font available to build the shaping fixture");
	}
	PreprocessedFontFace face = std::move(*fixture);
	CHECK(face.hasOpenTypeTables());

	const float reference = 16.0f;
	const std::vector<ShapedGlyph> pair = shapeText(face, U"AV", reference);
	REQUIRE(pair.size() == 2u);
	CHECK(pair[0].xAdvance > 0.0f);
	CHECK(pair[1].xAdvance > 0.0f);
	CHECK(pair[0].glyphIndex != pair[1].glyphIndex);
	CHECK(pair[0].codePoint == U'A');
	CHECK(pair[1].codePoint == U'V');

	const std::vector<ShapedGlyph> singleA = shapeText(face, U"A", reference);
	const std::vector<ShapedGlyph> singleV = shapeText(face, U"V", reference);
	REQUIRE(singleA.size() == 1u);
	REQUIRE(singleV.size() == 1u);
	// GPOS/kern positioning never increases the pair over the sum of the isolated advances.
	CHECK(pair[0].xAdvance + pair[1].xAdvance
		  <= singleA[0].xAdvance + singleV[0].xAdvance + 1e-3f);

	// Give 'A' a tile and the version 5 mappings; the layout must emit the shaped
	// glyph index and resolve it through findGlyph().
	const std::uint32_t aGlyph = singleA[0].glyphIndex;
	StoredCharacter tile;
	tile.valid = true;
	tile.width = 10;
	tile.height = 10;
	tile.horiBearingX = 0.0f;
	tile.horiBearingY = 10.0f;
	tile.metricWidth = 10.0f;
	tile.metricHeight = 10.0f;
	tile.horiAdvance = singleA[0].xAdvance;
	tile.advanceX = singleA[0].xAdvance;
	tile.glyphIndex = aGlyph;
	tile.glyphName = "A";
	face.glyphs[static_cast<std::uint32_t>(U'A')] = tile;
	face.codePointToGlyphIndex[static_cast<std::uint32_t>(U'A')] = aGlyph;
	face.glyphToCodePoints[aGlyph] = { static_cast<std::uint32_t>(U'A') };

	TextAttributes attributes;
	attributes.familyName = face.familyName;
	attributes.size = reference;
	auto lookup = [&face](const std::string&, FontWeight) { return &face; };
	const TextLayout layout = layoutRuns({ TextRun{ U"A", attributes } }, lookup);
	REQUIRE(layout.glyphs.size() == 1u);
	REQUIRE(layout.glyphs.front().glyphIndex.has_value());
	CHECK(*layout.glyphs.front().glyphIndex == aGlyph);
}

/** @brief A variation request built from a braced list, for the span-taking APIs. */
std::vector<Lotte::Text::VariationSetting> variationRequest(
	std::initializer_list<Lotte::Text::VariationSetting> settings)
{
	return std::vector<Lotte::Text::VariationSetting>(settings);
}

TEST_CASE("A variation request is clamped to the face's axes and named instances become settings",
  "[text][shaping][variations]")
{
	using namespace Lotte::Text;

	PreprocessedFontFace staticFace;
	CHECK_FALSE(staticFace.isVariableFont());
	CHECK(staticFace.findVariationAxis("wght") == nullptr);
	// A static face ignores a request instead of failing it.
	CHECK(staticFace.clampedVariations(variationRequest({ VariationSetting { "wght", 700.0f } }))
		.empty());

	PreprocessedFontFace face;
	face.variationAxes.push_back(VariationAxis { "wght", "Weight", 100.0f, 400.0f, 900.0f, 0 });
	face.variationAxes.push_back(VariationAxis { "wdth", "Width", 50.0f, 100.0f, 200.0f, 0 });
	face.namedInstances.push_back(NamedInstance { "Bold", "Test-Bold", { 700.0f, 100.0f } });
	face.namedInstances.push_back(NamedInstance { "Half", "Test-Half", { 500.0f } });
	CHECK(face.isVariableFont());
	REQUIRE(face.findVariationAxis("wght") != nullptr);
	CHECK(face.findVariationAxis("wght")->maxValue == Catch::Approx(900.0f));
	CHECK(face.findVariationAxis("ital") == nullptr);

	// Clamp to the axis range, drop tags the face does not declare, keep the request order.
	const std::vector<VariationSetting> clamped =
		face.clampedVariations(variationRequest({ VariationSetting { "wght", 10.0f },
			VariationSetting { "wdth", 1000.0f }, VariationSetting { "ital", 1.0f },
			VariationSetting { "wght", 650.0f } }));
	REQUIRE(clamped.size() == 3u);
	CHECK(clamped[0].tag == "wght");
	CHECK(clamped[0].value == Catch::Approx(100.0f));
	CHECK(clamped[1].tag == "wdth");
	CHECK(clamped[1].value == Catch::Approx(200.0f));
	CHECK(clamped[2].tag == "wght");
	CHECK(clamped[2].value == Catch::Approx(650.0f));

	// A non-finite value falls back to the axis default rather than reaching HarfBuzz.
	const std::vector<VariationSetting> replacement =
		face.clampedVariations(variationRequest({ VariationSetting { "wght",
			std::numeric_limits<float>::quiet_NaN() } }));
	REQUIRE(replacement.size() == 1u);
	CHECK(replacement[0].value == Catch::Approx(400.0f));

	// A named instance is a coordinate list over the axes in order; `instanceVariations` names them.
	const std::vector<VariationSetting> bold = face.namedInstanceVariations("Bold");
	REQUIRE(bold.size() == 2u);
	CHECK(bold[0] == VariationSetting { "wght", 700.0f });
	CHECK(bold[1] == VariationSetting { "wdth", 100.0f });
	const std::vector<VariationSetting> half = face.namedInstanceVariations("Half");
	REQUIRE(half.size() == 1u);
	CHECK(half[0] == VariationSetting { "wght", 500.0f });
	CHECK(face.namedInstanceVariations("Missing").empty());
	CHECK(face.findNamedInstance("Bold") != nullptr);
	CHECK(face.findNamedInstance("Missing") == nullptr);

	// The instance settings pass their own clamp unchanged: an instance is in range by definition.
	const std::vector<VariationSetting> checked = face.clampedVariations(bold);
	REQUIRE(checked.size() == 2u);
	CHECK(checked[0].value == Catch::Approx(700.0f));
	CHECK(checked[1].value == Catch::Approx(100.0f));

	// The values the shaper hands to `hb_font_set_variations`: tag bytes become `HB_TAG`,
	// the numbers are the clamped ones and an unknown axis never reaches HarfBuzz.
	const std::vector<hb_variation_t> hbValues = harfBuzzVariations(face,
		variationRequest({ VariationSetting { "wght", 10.0f }, VariationSetting { "ital", 1.0f } }));
	REQUIRE(hbValues.size() == 1u);
	CHECK(hbValues[0].tag == HB_TAG('w', 'g', 'h', 't'));
	CHECK(hbValues[0].value == Catch::Approx(100.0f));
	const std::vector<hb_variation_t> instanceValues = harfBuzzVariations(face, bold);
	REQUIRE(instanceValues.size() == 2u);
	CHECK(instanceValues[0].tag == HB_TAG('w', 'g', 'h', 't'));
	CHECK(instanceValues[0].value == Catch::Approx(700.0f));
	CHECK(instanceValues[1].tag == HB_TAG('w', 'd', 't', 'h'));
	// A static face converts nothing: the list is empty and HarfBuzz is never touched.
	CHECK(harfBuzzVariations(staticFace, variationRequest({ VariationSetting { "wght", 700.0f } }))
		.empty());
}

TEST_CASE("ShapeText applies variable-font coordinates with hb_font_set_variations",
  "[text][shaping][variations]")
{
	using namespace Lotte::Text;

	// A host variable font: the shaping fixture loads its fvar/HVAR tables like a WODF v5 face.
	std::optional<PreprocessedFontFace> fixture;
	for (const char* path : { "/usr/share/fonts/cascadia-code/CascadiaMono.ttf",
  "/usr/share/fonts/cascadia-code/CascadiaCode.ttf",
  "/usr/share/fonts/noto-emoji/NotoEmoji-VariableFont_wght.ttf" }) {
		hb_blob_t* blob = hb_blob_create_from_file_or_fail(path);
		if (blob == nullptr) {
			continue;
		}
		hb_face_t* hbFace = hb_face_create(blob, 0);
		hb_blob_destroy(blob);
		if (hbFace == nullptr) {
			continue;
		}
		PreprocessedFontFace candidate;
		candidate.familyName = "VariableShapingFixture";
		candidate.bitmapLogicalSize = 64;
		candidate.bitmapPadding = 8;
		candidate.bitmapSize = 16;
		for (const char* tag : { "cmap", "head", "hhea", "hmtx", "maxp", "OS/2", "name", "post",
 "GSUB", "GPOS", "GDEF", "fvar", "HVAR", "avar" }) {
			const hb_tag_t hbTag = HB_TAG(tag[0], tag[1], tag[2], tag[3]);
			hb_blob_t* table = hb_face_reference_table(hbFace, hbTag);
			unsigned int length = 0;
			const char* data = table != nullptr ? hb_blob_get_data(table, &length) : nullptr;
			if (data != nullptr && length != 0) {
				const std::byte* begin = reinterpret_cast<const std::byte*>(data);
				candidate.openTypeTables.emplace(std::string(tag, 4),
 std::vector<std::byte>(begin, begin + length));
			}
			if (table != nullptr) {
				hb_blob_destroy(table);
			}
		}
		if (candidate.openTypeTables.count("fvar") == 0) {
			hb_face_destroy(hbFace);
			continue;
		}
		// The axes come from HarfBuzz's own fvar reader, exactly the data a WODF v5 stores.
		const unsigned int axisCount = hb_ot_var_get_axis_count(hbFace);
		std::vector<hb_ot_var_axis_info_t> infos(axisCount);
		unsigned int filled = axisCount;
		if (axisCount != 0) {
			hb_ot_var_get_axis_infos(hbFace, 0, &filled, infos.data());
		}
		infos.resize(filled);
		for (const hb_ot_var_axis_info_t& info : infos) {
			VariationAxis axis;
			axis.tag.assign(1, static_cast<char>((info.tag >> 24) & 0xFF));
			axis.tag.push_back(static_cast<char>((info.tag >> 16) & 0xFF));
			axis.tag.push_back(static_cast<char>((info.tag >> 8) & 0xFF));
			axis.tag.push_back(static_cast<char>(info.tag & 0xFF));
			axis.minValue = info.min_value;
			axis.defaultValue = info.default_value;
			axis.maxValue = info.max_value;
			axis.flags = info.flags;
			candidate.variationAxes.push_back(axis);
		}
	hb_face_destroy(hbFace);
	fixture = std::move(candidate);
	break;
	}
	if (!fixture.has_value()) {
	SKIP("no host variable font available to build the variation fixture");
	}
	const PreprocessedFontFace face = std::move(*fixture);
	REQUIRE(face.isVariableFont());
	const VariationAxis* wght = face.findVariationAxis("wght");
	REQUIRE(wght != nullptr);

	const float reference = 16.0f;
	const auto advanceOf = [&face, reference](std::vector<VariationSetting> variations) {
	const std::vector<ShapedGlyph> shaped =
	shapeText(face, U"AV", reference, TextDirection::Auto, {}, variations);
	float total = 0.0f;
	for (const ShapedGlyph& glyph : shaped) {
	total += glyph.xAdvance;
	}
	return total;
	};

	// The empty request shapes the default instance, and passing an unknown axis changes nothing.
	const float atDefault = advanceOf(variationRequest({}));
	CHECK(atDefault > 0.0f);
	CHECK(advanceOf(variationRequest({ VariationSetting { "ital", 1.0f } }))
		== Catch::Approx(atDefault));
	// Out-of-range requests clamp to the axis range: the two ends of the clamp agree.
	const float atMin = advanceOf(variationRequest({ VariationSetting { "wght", wght->minValue } }));
	CHECK(advanceOf(variationRequest({ VariationSetting { "wght", -10000.0f } }))
		== Catch::Approx(atMin));
	const float atMax = advanceOf(variationRequest({ VariationSetting { "wght", wght->maxValue } }));
	CHECK(advanceOf(variationRequest({ VariationSetting { "wght", 10000.0f } }))
		== Catch::Approx(atMax));
	// The values the shaper hands HarfBuzz: the clamp is the face's, the tag is `HB_TAG`, and
	// the axes a coding font leaves alone are simply absent from the list. The host's variable
	// faces have a mono advance width, so HVAR deltas are zero and the shaped advances do not
	// move with `wght` - the conversion is the observable half, the shaping above the "well
	// formed at both ends" half.
	const std::vector<hb_variation_t> hbValues = harfBuzzVariations(face,
		variationRequest({ VariationSetting { "wght", 10000.0f },
			VariationSetting { "ital", 1.0f } }));
	REQUIRE(hbValues.size() == 1u);
	CHECK(hbValues[0].tag == HB_TAG('w', 'g', 'h', 't'));
	CHECK(hbValues[0].value == Catch::Approx(wght->maxValue));
	CHECK(harfBuzzVariations(face, variationRequest({})).empty());
	CHECK(atMax > 0.0f);
	CHECK(atMin > 0.0f);
}

TEST_CASE("TextRenderer clips runs per scissor rect and skips empty clips",
		  "[text][clip]")
{
	using namespace Lotte::Text;

	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	FontAtlasSettings atlasSettings;
	atlasSettings.pageWidth = 64;
	atlasSettings.pageHeight = 64;
	FontRepository repository(factory, atlasSettings);
	std::shared_ptr<PreprocessedFontFace> face = makeFace("ClipFace");
	addGlyph(*face, U'A', makeSdfPayload(8, 255, 255, 255));
	repository.addFace(face);

	TextRendererSettings settings;
	settings.viewportWidth = 200;
	settings.viewportHeight = 100;
	TextRenderer renderer(factory, repository, settings);

	TextRun run;
	run.text = U"A";
	run.attributes.familyName = "ClipFace";
	run.attributes.size = 16.0f;
	run.attributes.colour = glm::fvec4(1.0f);
	const TextLayout layout = layoutRuns({ run }, [&repository](const std::string& family, bool bold) {
		return repository.faceFor(family, bold);
	});
	REQUIRE(renderer.prepare(layout));

	renderer.beginFrame();
	CHECK(renderer.clipDepth() == 0u);
	const Lotte::Gfx::PixelRect full = renderer.clipRect();
	CHECK(full.x == Catch::Approx(0.0f));
	CHECK(full.y == Catch::Approx(0.0f));
	CHECK(full.width == Catch::Approx(200.0f));
	CHECK(full.height == Catch::Approx(100.0f));

	renderer.pushClip(Lotte::Gfx::PixelRect { 10.0f, 10.0f, 80.0f, 40.0f });
	renderer.pushClip(Lotte::Gfx::PixelRect { 50.0f, 20.0f, 100.0f, 50.0f });
	CHECK(renderer.clipDepth() == 2u);
	const Lotte::Gfx::PixelRect nested = renderer.clipRect();
	CHECK(nested.x == Catch::Approx(50.0f));
	CHECK(nested.y == Catch::Approx(20.0f));
	CHECK(nested.width == Catch::Approx(40.0f));
	CHECK(nested.height == Catch::Approx(30.0f));
	CHECK(renderer.render(layout) == 1u);

	renderer.popClip();
	CHECK(renderer.clipDepth() == 1u);
	CHECK(renderer.render(layout) == 1u);
	CHECK(renderer.queuedRunCount() == 2u);

	// Disjoint clip collapses to zero area and queues nothing.
	renderer.pushClip(Lotte::Gfx::PixelRect { 150.0f, 0.0f, 20.0f, 20.0f });
	CHECK(renderer.clipRect().width == Catch::Approx(0.0f));
	CHECK(renderer.render(layout) == 0u);
	renderer.popClip();

	commands.getCommandBuffer().onWriteBuffer([](auto& vec) { vec.clear(); });
	renderer.flush();
	std::vector<Kld::OpSetScissor> scissors;
	for (const Kld::GfxOp& op : writeOps(commands)) {
		if (op.opcode == Kld::Opcode::SetScissor) {
			scissors.push_back(op.opt.opSetScissor);
		}
	}
	REQUIRE(scissors.size() >= 2u);
	const Lotte::Gfx::PixelRect first = renderer.conventions().halRect(nested, 100.0f);
	const Lotte::Gfx::PixelRect second = renderer.conventions().halRect(
		Lotte::Gfx::PixelRect { 10.0f, 10.0f, 80.0f, 40.0f }, 100.0f);
	bool sawFirst = false;
	bool sawSecond = false;
	for (const Kld::OpSetScissor& s : scissors) {
		if (s.width == std::uint32_t(first.width) && s.height == std::uint32_t(first.height)) {
			sawFirst = true;
		}
		if (s.width == std::uint32_t(second.width) && s.height == std::uint32_t(second.height)) {
			sawSecond = true;
		}
	}
	CHECK(sawFirst);
	CHECK(sawSecond);

	renderer.beginFrame();
	CHECK(renderer.clipDepth() == 0u);
}

TEST_CASE("shapeTextInContext and layoutResolvedRuns preserve cross-run shaping context",
		  "[text][shaping][context]")
{
	using namespace Lotte::Text;

	std::optional<PreprocessedFontFace> fixture;
	for (const char* path : { "/usr/share/fonts/dejavu/DejaVuSans.ttf",
							  "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
							  "/usr/share/fonts/liberation-fonts/LiberationSans-Regular.ttf",
							  "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf" }) {
		fixture = loadShapingFace(path);
		if (fixture.has_value()) {
			break;
		}
	}
	if (!fixture.has_value()) {
		SKIP("no host TrueType font available to build the shaping context fixture");
	}
	PreprocessedFontFace face = std::move(*fixture);
	const float reference = 16.0f;
	const std::vector<ShapedGlyph> full = shapeText(face, U"AV", reference, TextDirection::LeftToRight, "en");
	const std::vector<ShapedGlyph> left = shapeTextInContext(face, U"AV", 0, 1, reference, TextDirection::LeftToRight, "en");
	const std::vector<ShapedGlyph> right = shapeTextInContext(face, U"AV", 1, 1, reference, TextDirection::LeftToRight, "en");
	REQUIRE(full.size() == 2u);
	REQUIRE(left.size() == 1u);
	REQUIRE(right.size() == 1u);
	CHECK(left[0].cluster == 0u);
	CHECK(right[0].cluster == 0u);
	CHECK(left[0].codePoint == U'A');
	CHECK(right[0].codePoint == U'V');
	CHECK(left[0].xAdvance == Catch::Approx(full[0].xAdvance).margin(1e-3f));
	CHECK(right[0].xAdvance == Catch::Approx(full[1].xAdvance).margin(1e-3f));

	// Add valid glyphs and index mappings for A and V so layoutResolvedRuns shapes them.
	for (const ShapedGlyph& g : full) {
		StoredCharacter ch;
		ch.valid = true;
		ch.width = 8;
		ch.height = 10;
		ch.horiBearingY = 10.0f;
		ch.metricWidth = 8.0f;
		ch.metricHeight = 10.0f;
		ch.horiAdvance = g.xAdvance;
		face.glyphs.emplace(static_cast<std::uint32_t>(g.codePoint), ch);
		face.glyphCharacters.emplace(g.glyphIndex, ch);
		face.codePointToGlyphIndex.emplace(static_cast<std::uint32_t>(g.codePoint), g.glyphIndex);
	}

	TextAttributes red;
	red.size = reference;
	red.colour = glm::fvec4(1.0f, 0.0f, 0.0f, 1.0f);
	TextAttributes blue = red;
	blue.colour = glm::fvec4(0.0f, 0.0f, 1.0f, 1.0f);
	blue.language = "en";

	TextLayoutOptions options;
	options.language = "en";
	const TextLayout singleRun = layoutResolvedRuns(
		{ ResolvedTextRun { &face, TextRun { U"AV", red }, TextDirection::LeftToRight } }, options);
	const TextLayout splitRuns = layoutResolvedRuns(
		{ ResolvedTextRun { &face, TextRun { U"A", red }, TextDirection::LeftToRight },
		  ResolvedTextRun { &face, TextRun { U"V", blue }, TextDirection::LeftToRight } }, options);
	REQUIRE(singleRun.glyphs.size() == 2u);
	REQUIRE(splitRuns.glyphs.size() == 2u);
	CHECK(splitRuns.endOffset.x == Catch::Approx(singleRun.endOffset.x).margin(1e-3f));
	CHECK(splitRuns.glyphs[1].position.x == Catch::Approx(singleRun.glyphs[1].position.x).margin(1e-3f));
	CHECK(splitRuns.styles.size() == 2u);
}

TEST_CASE("saveFontFace round-trips a version 5 face through MemoryDevice",
		  "[text][wodf][save]")
{
	using namespace Lotte::Text;

	auto face = makeFace("RoundTripFace");
	face->version = FontFaceVersion;
	face->weightClass = 600;
	face->kerning[U'A'][U'V'] = glm::fvec2(-1.5f, 0.0f);
	VariationAxis axis;
	axis.tag = "wght";
	axis.minValue = 100.0f;
	axis.defaultValue = 400.0f;
	axis.maxValue = 900.0f;
	face->variationAxes.push_back(axis);
	face->openTypeTables.emplace("head", std::vector<std::byte> { std::byte { 1 }, std::byte { 2 }, std::byte { 3 }, std::byte { 4 } });
	addGlyph(*face, U'A', makeSdfPayload(8, 128, 128, 128));
	StoredCharacter lig = face->glyphs.at(U'A');
	lig.glyphName = "f_i";
	face->glyphCharacters.emplace(42u, lig);

	Euph::Io::MemoryDevice device(Elv::Io::Mode::READ_WRITE);
	saveFontFace(device, *face);
	REQUIRE(device.size() > 0);
	REQUIRE(device.seek(0, Elv::Io::SeekOrigin::SET) == 0);

	const std::shared_ptr<PreprocessedFontFace> loaded = loadFontFace(device);
	REQUIRE(loaded != nullptr);
	CHECK(loaded->version == FontFaceVersion);
	CHECK(loaded->familyName == "RoundTripFace");
	CHECK(loaded->weightClass == 600u);
	REQUIRE(loaded->variationAxes.size() == 1u);
	CHECK(loaded->variationAxes[0].tag == "wght");
	CHECK(loaded->variationAxes[0].maxValue == Catch::Approx(900.0f));
	CHECK(loaded->kerning.at(U'A').at(U'V').x == Catch::Approx(-1.5f));
	REQUIRE(loaded->openTypeTables.count("head") == 1u);
	CHECK(loaded->openTypeTables.at("head").size() == 4u);
	CHECK(loaded->glyphs.count(U'A') == 1u);
	REQUIRE(loaded->glyphCharacters.count(42u) == 1u);
	CHECK(loaded->glyphCharacters.at(42u).glyphName == "f_i");
}

TEST_CASE("FontAtlas evicts the least-recently-used page when evictLruPage is enabled",
		  "[text][atlas][lru]")
{
	using namespace Lotte::Text;

	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	std::shared_ptr<PreprocessedFontFace> face = makeFace("LruFace");
	addGlyph(*face, U'A', makeSdfPayload(8, 255, 0, 0));
	addGlyph(*face, U'B', makeSdfPayload(8, 0, 255, 0));
	addGlyph(*face, U'C', makeSdfPayload(8, 0, 0, 255));

	// One 8x8 tile plus 1 px gutter on each side yields a 10x10 cell: exactly one tile per page.
	FontAtlasSettings strict;
	strict.pageWidth = 10;
	strict.pageHeight = 10;
	strict.gutter = 1;
	strict.maxPages = 2;
	strict.evictLruPage = false;
	FontAtlas strictAtlas(factory, face, strict);
	REQUIRE(strictAtlas.ensureGlyph(U'A'));
	REQUIRE(strictAtlas.ensureGlyph(U'B'));
	CHECK_THROWS_AS(strictAtlas.ensureGlyph(U'C'), std::runtime_error);

	FontAtlasSettings lru = strict;
	lru.evictLruPage = true;
	FontAtlas atlas(factory, face, lru);
	REQUIRE(atlas.ensureGlyph(U'A'));
	atlas.advanceFrame();
	REQUIRE(atlas.ensureGlyph(U'B'));
	atlas.advanceFrame();
	// Touch A (page 0) so B (page 1) becomes the least-recently-used page.
	REQUIRE(atlas.ensureGlyph(U'A'));
	REQUIRE(atlas.ensureGlyph(U'C'));
	CHECK(atlas.pageCount() == 2u);
	CHECK(atlas.evictionCount() == 1u);
	CHECK(atlas.findGlyph(U'A') != nullptr);
	CHECK(atlas.findGlyph(U'A')->page == 0u);
	CHECK(atlas.findGlyph(U'B') == nullptr);
	REQUIRE(atlas.findGlyph(U'C') != nullptr);
	CHECK(atlas.findGlyph(U'C')->page == 1u);
	// Evicted glyph B re-rasterizes cleanly on demand.
	REQUIRE(atlas.ensureGlyph(U'B'));
	CHECK(atlas.evictionCount() == 2u);
	CHECK(atlas.findGlyph(U'B') != nullptr);
}

TEST_CASE("TextLayout records consistent typographic vertical metrics across glyph shapes", "[text][layout]")
{
	std::shared_ptr<PreprocessedFontFace> face = makeFace("TypoMetrics");
	const auto addBox = [&](char32_t codePoint, std::uint32_t w, std::uint32_t h,
							std::int32_t bx, std::int32_t by, float advance) {
		StoredCharacter glyph;
		glyph.valid = true;
		glyph.width = w;
		glyph.height = h;
		glyph.bearingX = bx;
		glyph.bearingY = by;
		glyph.metricWidth = float(w);
		glyph.metricHeight = float(h);
		glyph.horiBearingX = float(bx);
		glyph.horiBearingY = float(by);
		glyph.horiAdvance = advance;
		glyph.advanceX = advance;
		face->glyphs[static_cast<std::uint32_t>(codePoint)] = std::move(glyph);
	};
	addBox(U'a', 6, 6, 0, 6, 7.0f);
	addBox(U'A', 8, 12, 0, 12, 9.0f);
	addBox(U'g', 7, 10, 0, 6, 8.0f);

	auto lookup = [&face](const std::string&, FontWeight) -> const PreprocessedFontFace* {
		return face.get();
	};
	Lotte::Text::TextAttributes attrs;
	attrs.familyName = "TypoMetrics";
	attrs.size = 14.0f;

	const auto layoutOf = [&](const std::u32string& text) {
		Lotte::Text::TextRunList runs;
		runs.push_back(Lotte::Text::TextRun{ text, attrs });
		return Lotte::Text::layoutRuns(runs, lookup);
	};
	const Lotte::Text::TextLayout layoutA = layoutOf(U"a");
	const Lotte::Text::TextLayout layoutAg = layoutOf(U"Ag");
	const Lotte::Text::TextLayout layoutgp = layoutOf(U"g");

	REQUIRE(layoutA.hasTypographicMetrics);
	REQUIRE(layoutAg.hasTypographicMetrics);
	REQUIRE(layoutgp.hasTypographicMetrics);
	CHECK(layoutA.typographicTop == Catch::Approx(-14.0f));
	CHECK(layoutA.typographicBottom == Catch::Approx(2.0f));
	CHECK(layoutA.typographicHeight() == Catch::Approx(16.0f));
	CHECK(layoutAg.typographicTop == Catch::Approx(layoutA.typographicTop));
	CHECK(layoutAg.typographicBottom == Catch::Approx(layoutA.typographicBottom));
	CHECK(layoutgp.typographicHeight() == Catch::Approx(layoutA.typographicHeight()));

	Lotte::Text::TextLayout moved = layoutA;
	moved.translate(glm::fvec2(10.0f, 25.0f));
	CHECK(moved.typographicTop == Catch::Approx(layoutA.typographicTop + 25.0f));
	CHECK(moved.typographicBottom == Catch::Approx(layoutA.typographicBottom + 25.0f));
	CHECK(moved.typographicHeight() == Catch::Approx(layoutA.typographicHeight()));

	moved.clear();
	CHECK_FALSE(moved.hasTypographicMetrics);
	CHECK(moved.typographicHeight() == Catch::Approx(0.0f));
}

TEST_CASE("Stylized SDF text emits gradient, shadow, outline, glow and tint attributes", "[text][style]")
{
	Lotte::CommandBuffer dispatcher;
	Lotte::Gfx::ResourceFactory factory(dispatcher);
	Lotte::Text::FontRepository repository(factory);
	std::shared_ptr<PreprocessedFontFace> face = makeFace("Stylized");
	addGlyph(*face, U'X', makeSdfPayload(8, 255, 255, 255));
	repository.addFace(face);

	Lotte::Text::TextAttributes attrs;
	attrs.familyName = "Stylized";
	attrs.size = 14.0f;
	attrs.colour = glm::fvec4(1.0f, 0.9f, 0.2f, 1.0f);
	attrs.bottomColour = glm::fvec4(0.8f, 0.3f, 0.1f, 1.0f);
	attrs.outlineColour = glm::fvec4(0.0f, 0.0f, 0.0f, 1.0f);
	attrs.outlineWidth = 1.5f;
	attrs.shadowColour = glm::fvec4(0.1f, 0.1f, 0.2f, 0.7f);
	attrs.shadowOffset = glm::fvec2(2.0f, 3.0f);
	attrs.shadowSoftness = 1.25f;
	attrs.glowColour = glm::fvec4(0.2f, 0.8f, 1.0f, 0.6f);
	attrs.glowRadius = 4.0f;

	Lotte::Text::TextRunList runs;
	runs.push_back(Lotte::Text::TextRun{ U"X", attrs });
	const Lotte::Text::TextLayout layout = Lotte::Text::layoutRuns(
		runs, [&repository](const std::string& family, FontWeight weight) {
			return repository.faceFor(family, weight);
		});

	Lotte::Text::TextRendererSettings settings {};
	settings.viewportWidth = 640;
	settings.viewportHeight = 480;
	Lotte::Text::TextRenderer renderer(factory, repository, settings);
	(void)renderer.prepare(layout);
	renderer.beginFrame();
	renderer.pushOpacity(0.5f);
	CHECK(renderer.render(layout) == 1u);
	renderer.popOpacity();
	renderer.flush();

	std::size_t vertexCount = 0;
	const Lotte::Text::TextGuiVertex* vertices = uploadedTextVertices(dispatcher, vertexCount);
	REQUIRE(vertices != nullptr);
	// 4 shadow vertices + 4 main glyph vertices.
	REQUIRE(vertexCount == 8u);
	CHECK(vertices[0].effectParams.z == Catch::Approx(1.25f));
	CHECK(vertices[0].colour.a == Catch::Approx(0.35f)); // 0.7 * 0.5 opacity
	CHECK(vertices[4].colour.g == Catch::Approx(0.9f));  // top colour
	CHECK(vertices[6].colour.g == Catch::Approx(0.3f));  // bottom gradient colour
	CHECK(vertices[4].colour.a == Catch::Approx(0.5f));
	CHECK(vertices[4].outlineColour.a == Catch::Approx(0.5f));
	CHECK(vertices[4].glowColour.b == Catch::Approx(1.0f));
	CHECK(vertices[4].effectParams.x == Catch::Approx(1.5f));
	CHECK(vertices[4].effectParams.y == Catch::Approx(4.0f));
}
