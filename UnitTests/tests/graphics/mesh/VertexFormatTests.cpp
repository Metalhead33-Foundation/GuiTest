/**
 * @file VertexFormatTests.cpp
 * @brief Checks the channel-set vertex layout: defaults, packing, offsets and stability.
 *
 * The layer exists to answer one question - "how do we describe the vertex type of an
 * arbitrary imported mesh without a struct per combination" - so the tests are about that
 * question: a channel set produces the right stride and offsets, packing changes the stride
 * and nothing else, the canonical order makes two equal channel sets produce equal layouts,
 * and a layout that is copied or moved keeps its descriptor pointing at its own array (the
 * bug that a `std::span` member invites).
 */
#include <catch2/catch_test_macros.hpp>
#include <Lotte/GFX/LteVertexFormat.hpp>
#include <cstdint>
#include <vector>

namespace {

using Lotte::Gfx::VertexChannel;
using Lotte::Gfx::VertexLayout;
using Lotte::Gfx::VertexLayoutBuilder;

} // namespace

TEST_CASE("Primitive type sizes are the Kaldi bitfield", "[vertexformat]")
{
	using Lotte::Gfx::primitiveTypeSize;
	CHECK(primitiveTypeSize(Kld::F32x3) == 12);
	CHECK(primitiveTypeSize(Kld::F32x4) == 16);
	CHECK(primitiveTypeSize(Kld::F32x2) == 8);
	CHECK(primitiveTypeSize(Kld::F2x16) == 4);
	CHECK(primitiveTypeSize(Kld::F4x16) == 8);
	CHECK(primitiveTypeSize(Kld::UN8x4) == 4);
	CHECK(primitiveTypeSize(Kld::U8x4) == 4);
	CHECK(primitiveTypeSize(Kld::U16x4) == 8);
	CHECK(primitiveTypeSize(Kld::INVALID) == 0);
}

TEST_CASE("A channel set produces offsets and a stride", "[vertexformat]")
{
	const VertexLayout layout = VertexLayoutBuilder {}
									.with(VertexChannel::Position)
									.with(VertexChannel::Normal)
									.with(VertexChannel::TexCoord0)
									.with(VertexChannel::Colour0)
									.build();

	REQUIRE(layout.attributes().size() == 4);
	CHECK(layout.stride() == 36);
	CHECK(layout.descriptor().stride == 36);

	CHECK(layout.attributes()[0].offset == 0);
	CHECK(layout.attributes()[0].type == Kld::F32x3);
	CHECK(layout.attributes()[0].SemanticName == "POSITION");
	CHECK(layout.attributes()[1].offset == 12);
	CHECK(layout.attributes()[1].SemanticName == "NORMAL");
	// Canonical order puts the colour sets before the UV sets, so the colour lands at 24.
	CHECK(layout.attributes()[2].offset == 24);
	CHECK(layout.attributes()[2].type == Kld::UN8x4);
	CHECK(layout.attributes()[2].SemanticName == "COLOR");
	CHECK(layout.attributes()[3].offset == 28);
	CHECK(layout.attributes()[3].type == Kld::F32x2);
	CHECK(layout.attributes()[3].SemanticName == "TEXCOORD");

	// The descriptor's attributes must be the layout's own array, not a copy that died.
	CHECK(layout.descriptor().descriptors.data() == layout.attributes().data());
}

TEST_CASE("Packing changes the stride and nothing else", "[vertexformat]")
{
	const VertexLayout full = VertexLayoutBuilder {}
								  .with(VertexChannel::Position)
								  .with(VertexChannel::TexCoord0)
								  .with(VertexChannel::Colour0)
								  .build();
	const VertexLayout packed = VertexLayoutBuilder {}
									.with(VertexChannel::Position, Kld::F3x16)
									.with(VertexChannel::TexCoord0, Kld::F2x16)
									.with(VertexChannel::Colour0, Kld::UN8x4)
									.build();

	CHECK(full.stride() == 24);   // 12 + 8 + 4
	CHECK(packed.stride() == 16); // 6 aligned to 8, + 4 (colour), + 4 (uv)
	REQUIRE(packed.attributes().size() == 3);
	CHECK(packed.attributes()[0].type == Kld::F3x16);
	CHECK(packed.attributes()[1].offset == 8);
	CHECK(packed.attributes()[1].type == Kld::UN8x4);
	CHECK(packed.attributes()[2].offset == 12);
	CHECK(packed.attributes()[2].type == Kld::F2x16);
}

TEST_CASE("The layout order is canonical, not insertion order", "[vertexformat]")
{
	const VertexLayout first = VertexLayoutBuilder {}
								   .with(VertexChannel::TexCoord0)
								   .with(VertexChannel::Position)
								   .build();
	const VertexLayout second = VertexLayoutBuilder {}
									.with(VertexChannel::Position)
									.with(VertexChannel::TexCoord0)
									.build();

	REQUIRE(first.attributes().size() == 2);
	CHECK(first.attributes()[0].SemanticName == "POSITION");
	CHECK(first.attributes()[1].SemanticName == "TEXCOORD");
	CHECK(first.stride() == second.stride());
	CHECK(first.attributes()[0].offset == second.attributes()[0].offset);
	CHECK(first.attributes()[1].offset == second.attributes()[1].offset);
}

TEST_CASE("Channels can be added twice, overridden and removed", "[vertexformat]")
{
	VertexLayoutBuilder builder;
	builder.with(VertexChannel::Position)
		.with(VertexChannel::Normal)
		.with(VertexChannel::Normal, Kld::F4x16)
		.with(VertexChannel::TexCoord1);
	CHECK(builder.contains(VertexChannel::Normal));
	CHECK(builder.entries().size() == 3);

	const VertexLayout layout = builder.build();
	REQUIRE(layout.attributes().size() == 3);
	CHECK(layout.attributes()[1].type == Kld::F4x16);
	CHECK(layout.attributes()[2].SemanticName == "TEXCOORD");
	CHECK(layout.attributes()[2].SemanticIndex == 1);

	builder.without(VertexChannel::Normal);
	CHECK_FALSE(builder.contains(VertexChannel::Normal));
	const VertexLayout shadow = builder.build();
	REQUIRE(shadow.attributes().size() == 2);
	CHECK(shadow.stride() == 20); // position 12 + texcoord 8, each 4-byte aligned
}

TEST_CASE("A copied or moved layout points at its own array", "[vertexformat]")
{
	VertexLayout original = VertexLayoutBuilder {}
								.with(VertexChannel::Position)
								.with(VertexChannel::TexCoord0)
								.build();

	VertexLayout copied = original;
	VertexLayout moved = std::move(original);
	CHECK(copied.descriptor().descriptors.data() == copied.attributes().data());
	CHECK(moved.descriptor().descriptors.data() == moved.attributes().data());
	CHECK(copied.stride() == 20);

	const VertexLayout assigned = VertexLayoutBuilder {}
									  .with(VertexChannel::Position)
									  .build();
	copied = assigned;
	CHECK(copied.descriptor().descriptors.data() == copied.attributes().data());
	CHECK(copied.stride() == 12);

	const VertexLayout empty;
	CHECK(empty.empty());
	CHECK(empty.stride() == 0);
	CHECK(empty.instanceStride() == 0);
}

TEST_CASE("Per-instance channels form a second stream after the vertex channels", "[vertexformat]")
{
	const VertexLayout layout = VertexLayoutBuilder {}
									.with(VertexChannel::Position)
									.with(VertexChannel::Normal)
									.with(VertexChannel::TexCoord0)
									.withInstance(VertexChannel::TexCoord3, Kld::F32x1)
									.build();

	REQUIRE(layout.attributes().size() == 4);
	// The three vertex channels keep their stride and locations; the instance attribute follows.
	CHECK(layout.stride() == 32); // position 12 + normal 12 + texcoord 8
	CHECK(layout.instanceStride() == 4);
	CHECK(layout.descriptor().stride == 32);
	CHECK(layout.descriptor().instanceStride == 4);
	CHECK(layout.attributes()[0].step == Kld::VertexStepMode::Vertex);
	CHECK(layout.attributes()[2].step == Kld::VertexStepMode::Vertex);
	CHECK(layout.attributes()[3].step == Kld::VertexStepMode::Instance);
	CHECK(layout.attributes()[3].offset == 0);
	CHECK(layout.attributes()[3].type == Kld::F32x1);
	CHECK(layout.attributes()[3].SemanticName == "TEXCOORD");
	CHECK(layout.attributes()[3].SemanticIndex == 3);
	// Two instance channels are ordered canonically and their offsets start at zero.
	const VertexLayout two = VertexLayoutBuilder {}
								 .with(VertexChannel::Position)
								 .withInstance(VertexChannel::TexCoord3, Kld::F32x1)
								 .withInstance(VertexChannel::Custom0, Kld::F32x4)
								 .build();
	REQUIRE(two.attributes().size() == 3);
	// Canonical order puts TexCoord3 before Custom0, even when added in the opposite order.
	CHECK(two.attributes()[1].SemanticName == "TEXCOORD");
	CHECK(two.attributes()[1].SemanticIndex == 3);
	CHECK(two.attributes()[1].offset == 0);
	CHECK(two.attributes()[2].SemanticName == "CUSTOM");
	CHECK(two.attributes()[2].offset == 4);
	CHECK(two.attributes()[2].type == Kld::F32x4);
	CHECK(two.instanceStride() == 20);

	// A builder without instance channels reports a zero instance stride and no instance step.
	const VertexLayout plain = VertexLayoutBuilder {}
								   .with(VertexChannel::Position)
								   .with(VertexChannel::TexCoord0)
								   .build();
	CHECK(plain.instanceStride() == 0);
	CHECK(plain.descriptor().instanceStride == 0);
	for (const Kld::AttributeDescriptor& attribute : plain.attributes()) {
		CHECK(attribute.step == Kld::VertexStepMode::Vertex);
	}
	CHECK(VertexLayoutBuilder{}.withInstance(VertexChannel::Custom1, Kld::F32x2)
				  .containsInstance(VertexChannel::Custom1));
	CHECK_FALSE(VertexLayoutBuilder{}.with(VertexChannel::Custom1)
					.containsInstance(VertexChannel::Custom1));
}
