/**
 * @file PingPongTests.cpp
 * @brief Two buffers taking turns: the pattern every multi-pass effect is built on.
 */
#include <catch2/catch_test_macros.hpp>
#include <Lotte/GFX/LtePingPong.hpp>
#include <Lotte/LteKld.hpp>
#include <algorithm>
#include <vector>

namespace {

std::vector<Kld::GfxOp> writeOps(Lotte::CommandBuffer& dispatcher)
{
	std::vector<Kld::GfxOp> ops;
	dispatcher.getCommandBuffer().onWriteBuffer(
		[&ops](const auto& vec) { ops.assign(vec.begin(), vec.end()); });
	return ops;
}

std::size_t countOps(const std::vector<Kld::GfxOp>& ops, Kld::Opcode opcode)
{
	return static_cast<std::size_t>(
		std::count_if(ops.begin(), ops.end(),
					  [opcode](const Kld::GfxOp& op) { return op.opcode == opcode; }));
}

} // namespace

TEST_CASE("A generic pair trades its sides on demand", "[pingpong][gfx]")
{
	Lotte::Gfx::PingPong<std::vector<int> > pair(std::vector<int> { 1, 2, 3 },
												 std::vector<int> { 0, 0, 0 });
	CHECK(pair.readIndex() == 0);
	CHECK(pair.read()[0] == 1);
	CHECK(pair.write()[0] == 0);

	// A "pass" writes into the write side.
	pair.write()[0] = 42;
	pair.swap();
	CHECK(pair.readIndex() == 1);
	CHECK(pair.read()[0] == 42);
	CHECK(pair.write()[0] == 1); // the old read side is now the scratch buffer

	// Two swaps return the roles, and no data was copied to make either move.
	pair.swap();
	CHECK(pair.readIndex() == 0);
	CHECK(pair.read()[0] == 1);
	CHECK(pair.write()[0] == 42);
}

TEST_CASE("A texture pair records two identical creates", "[pingpong][gfx]")
{
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	Lotte::Gfx::PingPong<Lotte::Texture> pair = Lotte::Gfx::createPingPongTexture(
		factory, Kld::TextureFormat::RGBA16F, 320, 180);
	REQUIRE(Lotte::Gfx::isValid(pair));

	const std::vector<Kld::GfxOp> ops = writeOps(commands);
	CHECK(countOps(ops, Kld::Opcode::CreateTexture2D) == 2);
	// The two sides are different handles with the same description.
	CHECK(pair.read().id() != pair.write().id());
	const auto first = std::find_if(ops.begin(), ops.end(), [](const Kld::GfxOp& op) {
		return op.opcode == Kld::Opcode::CreateTexture2D;
	});
	REQUIRE(first != ops.end());
	CHECK(first->opt.opCreateTexture2D.width == 320);
	CHECK(first->opt.opCreateTexture2D.height == 180);
	CHECK(first->opt.opCreateTexture2D.format == Kld::TextureFormat::RGBA16F);

	const Kld::HandleId before = pair.read().id();
	pair.swap();
	CHECK(pair.read().id() != before);
	CHECK(pair.write().id() == before);
}

TEST_CASE("Dropping a texture pair records both destroys", "[pingpong][gfx]")
{
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	{
		Lotte::Gfx::PingPong<Lotte::Texture> pair =
			Lotte::Gfx::createPingPongTexture(factory, Kld::TextureFormat::RGBA8U, 16, 16);
		REQUIRE(Lotte::Gfx::isValid(pair));
	}
	const std::vector<Kld::GfxOp> ops = writeOps(commands);
	CHECK(countOps(ops, Kld::Opcode::DestroyTexture) == 2);
}

TEST_CASE("An empty pair is reported, not assumed valid", "[pingpong][gfx]")
{
	const Lotte::Gfx::PingPong<Lotte::Texture> empty;
	CHECK_FALSE(Lotte::Gfx::isValid(empty));

	// The image overload answers for images: both sides must be the same size.
	using Image = Euph::Media::Image::Image2D<Euph::Media::Image::PixelRGBA_U8>;
	CHECK_FALSE(Lotte::Gfx::isValid(Lotte::Gfx::PingPong<Image>()));
	CHECK(Lotte::Gfx::isValid(Lotte::Gfx::PingPong<Image>(Image(8, 8), Image(8, 8))));
	CHECK_FALSE(Lotte::Gfx::isValid(Lotte::Gfx::PingPong<Image>(Image(8, 8), Image(8, 4))));
}

TEST_CASE("An empty description is refused by the factory", "[pingpong][gfx]")
{
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	CHECK_THROWS(Lotte::Gfx::createPingPongTexture(factory, Kld::TextureFormat::RGBA8U, 0, 16));
	CHECK_THROWS(Lotte::Gfx::createPingPongTexture(factory, Kld::TextureFormat::RGBA8U, 16, 0));
}
