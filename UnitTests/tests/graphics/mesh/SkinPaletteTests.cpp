/**
 * @file SkinPaletteTests.cpp
 * @brief Checks the joint palette: composition, the texel image, and the storage upload.
 *
 * The palette is the one place skinning arithmetic happens, so it is tested without a shader:
 * `jointWorld * inverseBind` is checked against a translate/untranslate pair (where the answer
 * is the identity), the `RGBA32F` fallback image is checked for its four-texels-per-matrix
 * layout, and the SSBO upload is checked by reading the recorded operations.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Kaldi/KldCommandBuffer.hpp>
#include <Lotte/GFX/LteSkinPalette.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <vector>

namespace {

using namespace Lotte::Gfx;
using Lotte::CommandBuffer;

/// @brief Swaps the command buffers and copies what the backend would have received.
/// @param commands Dispatcher to read.
/// @return The recorded operations.
std::vector<Kld::GfxOp> readOps(CommandBuffer& commands)
{
	commands.getCommandBuffer().swapBuffers();
	std::vector<Kld::GfxOp> ops;
	commands.getCommandBuffer().onReadBuffer(
		[&ops](const auto& buffer) { ops.assign(buffer.begin(), buffer.end()); });
	return ops;
}

} // namespace

TEST_CASE("A palette composes jointWorld with inverseBind", "[skin]")
{
	SkinPalette palette(2);
	CHECK(palette.jointCount() == 2);
	// A joint that moved away and whose bind pose was the origin: world * inverse(bind) maps
	// the bind pose back onto the joint, so the palette entry is the identity translation.
	const glm::mat4 bind = glm::translate(glm::mat4(1.0f), glm::vec3(1.0f, 2.0f, 3.0f));
	palette.setJoint(0, bind, glm::inverse(bind));
	CHECK(palette.matrices()[0][3].x == Catch::Approx(0.0f).margin(1e-5f));
	CHECK(palette.matrices()[0][3].y == Catch::Approx(0.0f).margin(1e-5f));

	// Unmoved joints keep the identity, and an out-of-range write is ignored.
	palette.setJoint(5, bind);
	CHECK(palette.matrices()[1][3].z == Catch::Approx(0.0f));

	// A joint that moved by (0, 1, 0) from its bind pose translates its vertices by that much.
	palette.setJoint(1, bind * glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 1.0f, 0.0f)),
					 glm::inverse(bind));
	CHECK(palette.matrices()[1][3].y == Catch::Approx(1.0f).margin(1e-5f));

	palette.resize(4);
	CHECK(palette.jointCount() == 4);
	CHECK(palette.matrices()[3][3].x == Catch::Approx(0.0f)); // new joints are identities
}

TEST_CASE("The palette's texel form is four texels per matrix", "[skin]")
{
	SkinPalette palette(2);
	glm::mat4 matrix(1.0f);
	matrix[0][0] = 2.0f;
	matrix[3][2] = 7.0f; // translation z, the value that must survive the packing
	palette.setJoint(1, matrix);

	const std::vector<float> image = palette.texels();
	REQUIRE(image.size() == 2 * 16);
	// Texel (c, j) holds column c of joint j: joint 1 starts at texel 4.
	CHECK(image[16 + 0 * 4 + 0] == Catch::Approx(2.0f));  // column 0, component 0
	CHECK(image[16 + 3 * 4 + 2] == Catch::Approx(7.0f));  // column 3, component 2
	CHECK(palette.bytes().size() == 2 * sizeof(glm::mat4));
}

TEST_CASE("The palette uploads into a storage buffer", "[skin][upload]")
{
	CommandBuffer commands;
	UploadedSkinPalette palette(3);
	CHECK_FALSE(palette.isValid());
	CHECK(palette.sizeBytes() == 3 * sizeof(glm::mat4));

	palette.recordCreate(commands);
	REQUIRE(palette.isValid());
	const std::vector<Kld::GfxOp> create = readOps(commands);
	REQUIRE(create.size() == 1);
	CHECK(create[0].opcode == Kld::Opcode::CreateBufferObject);
	CHECK(create[0].opt.opCreateBufferObject.size == 3 * sizeof(glm::mat4));
	CHECK(create[0].opt.opCreateBufferObject.policy == Kld::BUFFER_USAGE_STORAGE);
	CHECK(create[0].opt.opCreateBufferObject.data == palette.palette().bytes().data());

	palette.palette().setJoint(0, glm::mat4(1.0f));
	palette.recordUpdate(commands);
	const std::vector<Kld::GfxOp> update = readOps(commands);
	REQUIRE(update.size() == 1);
	CHECK(update[0].opcode == Kld::Opcode::UpdateBufferObject);
	CHECK(update[0].opt.opUpdateBufferObject.size == 3 * sizeof(glm::mat4));
}

TEST_CASE("An empty palette records nothing", "[skin][upload]")
{
	CommandBuffer commands;
	UploadedSkinPalette palette;
	palette.recordCreate(commands);
	palette.recordUpdate(commands);
	CHECK_FALSE(palette.isValid());
	CHECK(readOps(commands).empty());
}

TEST_CASE("A dual quaternion round-trips a rigid matrix", "[skin][dualquaternion]")
{
	// A rotation about z and a translation: the encoding has to carry both, and the decode has
	// to reproduce the matrix - the CPU mirror of `skin_common.hlsl`'s conversion.
	const glm::mat4 rotation = glm::rotate(glm::mat4(1.0f), glm::radians(90.0f),
		glm::vec3(0.0f, 0.0f, 1.0f));
	const glm::mat4 matrix = glm::translate(glm::mat4(1.0f), glm::vec3(1.0f, -2.0f, 3.0f))
		* rotation;
	const DualQuaternion encoded = DualQuaternion::fromMatrix(matrix);
	CHECK(encoded.real.w >= 0.0f);
	const glm::mat4 decoded = encoded.toMatrix();
	for (glm::length_t column = 0; column < 4; ++column) {
		for (glm::length_t row = 0; row < 3; ++row) {
			CHECK(decoded[column][row] == Catch::Approx(matrix[column][row]).margin(1e-5f));
		}
	}
	CHECK(decoded[3].x == Catch::Approx(1.0f).margin(1e-5f));
	CHECK(decoded[3].y == Catch::Approx(-2.0f).margin(1e-5f));
	CHECK(decoded[3].z == Catch::Approx(3.0f).margin(1e-5f));

	// The identity encodes as the identity, and a degenerate matrix falls back to it.
	const DualQuaternion identity = DualQuaternion::fromMatrix(glm::mat4(1.0f));
	CHECK(identity.real.w == Catch::Approx(1.0f));
	CHECK(identity.toMatrix() == glm::mat4(1.0f));
	const DualQuaternion singular = DualQuaternion::fromMatrix(glm::mat4(0.0f));
	CHECK(singular.toMatrix() == glm::mat4(1.0f));
}

TEST_CASE("The palette packs a dual quaternion as two texels a joint", "[skin][dualquaternion]")
{
	SkinPalette palette(2);
	const glm::mat4 moved = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 1.0f, 0.0f));
	palette.setJoint(1, moved);

	CHECK(SkinPalette::payloadBytes(SkinPaletteForm::DualQuaternion) == 32u);
	CHECK(SkinPalette::texelWidth(SkinPaletteForm::DualQuaternion) == 2u);
	const std::vector<float> image = palette.texels(SkinPaletteForm::DualQuaternion);
	REQUIRE(image.size() == 2 * 8);
	// Joint 0 is the identity: its real part ends in w = 1 and its dual part is zero.
	CHECK(image[3] == Catch::Approx(1.0f));
	CHECK(image[4] == Catch::Approx(0.0f));
	// Joint 1 starts at row 1: real (0, 0, 0, 1) at texels (0, 1), dual 0.5 * t at (1, 1) - the
	// y component of `0.5 * (0, 1, 0) * identity` is 0.5.
	CHECK(image[8 + 3] == Catch::Approx(1.0f));
	CHECK(image[12 + 1] == Catch::Approx(0.5f));

	// The matrix payload is still four texels a joint.
	CHECK(SkinPalette::texelWidth(SkinPaletteForm::Matrix) == 4u);
	CHECK(palette.texels().size() == 2 * 16);
	CHECK(palette.payload(SkinPaletteForm::DualQuaternion).size() == 2 * 32u);
	CHECK(palette.payload(SkinPaletteForm::Matrix).size() == 2 * sizeof(glm::mat4));
}

TEST_CASE("A dual-quaternion palette uploads eight floats a joint", "[skin][upload][dualquaternion]")
{
	CommandBuffer commands;
	UploadedSkinPalette palette(3, SkinPaletteForm::DualQuaternion);
	CHECK(palette.form() == SkinPaletteForm::DualQuaternion);
	CHECK(palette.sizeBytes() == 3u * 32u);

	palette.recordCreate(commands);
	REQUIRE(palette.isValid());
	const std::vector<Kld::GfxOp> create = readOps(commands);
	REQUIRE(create.size() == 1);
	CHECK(create[0].opcode == Kld::Opcode::CreateBufferObject);
	CHECK(create[0].opt.opCreateBufferObject.size == 3u * 32u);
	// The payload is the owned conversion, not the matrix array.
	CHECK(create[0].opt.opCreateBufferObject.data != palette.palette().bytes().data());

	palette.palette().setJoint(0, glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 2.0f, 0.0f)));
	palette.recordUpdate(commands);
	const std::vector<Kld::GfxOp> update = readOps(commands);
	REQUIRE(update.size() == 1);
	CHECK(update[0].opcode == Kld::Opcode::UpdateBufferObject);
	CHECK(update[0].opt.opUpdateBufferObject.size == 3u * 32u);
	// Joint 0 moved up by two: `0.5 * (0, 2, 0) * identity` puts 1.0 in the dual part's y, which
	// is component 5 of the joint's eight floats.
	const float* uploaded = static_cast<const float*>(update[0].opt.opUpdateBufferObject.data);
	REQUIRE(uploaded != nullptr);
	CHECK(uploaded[3] == Catch::Approx(1.0f));
	CHECK(uploaded[5] == Catch::Approx(1.0f));
}

TEST_CASE("A palette texture is four texels wide, or two for dual quaternions", "[skin][upload]")
{
	CommandBuffer commands;
	UploadedSkinPaletteTexture palette(3);
	CHECK(palette.form() == SkinPaletteForm::Matrix);
	CHECK(palette.width() == 4u);
	CHECK(palette.height() == 3u);
	CHECK_FALSE(palette.isValid());

	palette.recordCreate(commands);
	REQUIRE(palette.isValid());
	const std::vector<Kld::GfxOp> create = readOps(commands);
	REQUIRE(create.size() == 1);
	CHECK(create[0].opcode == Kld::Opcode::CreateTexture2D);
	CHECK(create[0].opt.opCreateTexture2D.format == Kld::TextureFormat::RGBA32F);
	CHECK(create[0].opt.opCreateTexture2D.width == 4u);
	CHECK(create[0].opt.opCreateTexture2D.height == 3u);

	palette.palette().setJoint(1, glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 5.0f, 0.0f)));
	palette.recordUpdate(commands);
	const std::vector<Kld::GfxOp> update = readOps(commands);
	REQUIRE(update.size() == 1);
	CHECK(update[0].opcode == Kld::Opcode::UpdateTexture2D);
	CHECK(update[0].opt.opUpdateTexture2D.format == Kld::TextureFormat::RGBA32F);
	CHECK(update[0].opt.opUpdateTexture2D.width == 4u);
	CHECK(update[0].opt.opUpdateTexture2D.height == 3u);

	UploadedSkinPaletteTexture dual(2, SkinPaletteForm::DualQuaternion);
	CHECK(dual.width() == 2u);
	CHECK(dual.height() == 2u);
	dual.recordCreate(commands);
	REQUIRE(dual.isValid());
	const std::vector<Kld::GfxOp> dualOps = readOps(commands);
	REQUIRE(dualOps.size() == 1);
	CHECK(dualOps[0].opcode == Kld::Opcode::CreateTexture2D);
	CHECK(dualOps[0].opt.opCreateTexture2D.width == 2u);
	CHECK(dualOps[0].opt.opCreateTexture2D.height == 2u);
}
