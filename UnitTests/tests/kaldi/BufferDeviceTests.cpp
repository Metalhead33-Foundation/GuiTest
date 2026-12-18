/**
 * @file BufferDeviceTests.cpp
 * @brief `isValid()` on the in-memory devices: what a buffer can actually get wrong.
 *
 * A memory device has no file handle to lose, so "valid" was historically answered with a
 * constant. It is not constant: every one of these classes clamps reads with arithmetic on a
 * cursor, and a cursor outside the storage makes that subtraction underflow. These tests pin the
 * states that are reachable through ordinary use - a seek past the end, a negative relative seek,
 * a wrapper built over a null pointer - and the fact that a legal seek repairs them.
 */
#include <catch2/catch_test_macros.hpp>
#include <Euphemy/Io/EuphBufferDevice.hpp>
#include <array>
#include <cstring>
#include <vector>

TEST_CASE("A read-only wrapper is valid unless it was built over nothing", "[io][device]")
{
	std::array<std::byte, 8> bytes {};
	Euph::Io::ReadOnlyBufferWrapper overData(bytes.data(), bytes.size());
	CHECK(overData.isValid());

	// Empty is a legitimate buffer: reads return EOF immediately.
	Euph::Io::ReadOnlyBufferWrapper empty(bytes.data(), 0);
	CHECK(empty.isValid());

	// A null pointer with a size is not something to read from.
	Euph::Io::ReadOnlyBufferWrapper overNothing(nullptr, 16);
	CHECK_FALSE(overNothing.isValid());
}

TEST_CASE("A static buffer tracks the cursor its writes rely on", "[io][device]")
{
	std::array<std::byte, 16> bytes {};
	Euph::Io::StaticBufferWrapper device(bytes.data(), bytes.size());
	REQUIRE(device.isValid());

	const char text[] = "0123456789";
	REQUIRE(device.write(text, 1, 10) == 10);
	CHECK(device.tell() == 10);
	// Writing up to the last byte is legal; the cursor may sit exactly at the end.
	CHECK(device.isValid());

	REQUIRE(device.seek(0, Elv::Io::SeekOrigin::SET) == 0);
	CHECK(device.isValid());

	// Past the end: this class documents that it does not bounds-check, so the state has to be
	// reported rather than discovered later as a heap overflow.
	REQUIRE(device.seek(20, Elv::Io::SeekOrigin::SET) == 0);
	CHECK_FALSE(device.isValid());

	REQUIRE(device.seek(0, Elv::Io::SeekOrigin::SET) == 0);
	CHECK(device.isValid());
}

TEST_CASE("A chunked buffer reports a cursor outside its storage", "[io][device]")
{
	Euph::Io::UniqueChunkedArrayBuffer<> device;
	// The constructor allocates the first chunk, so an untouched device is usable.
	REQUIRE(device.isValid());

	const std::vector<char> payload(100, 'x');
	REQUIRE(device.write(payload.data(), 1, payload.size()) == payload.size());
	CHECK(device.size() == 100);
	CHECK(device.isValid()); // cursor == size is legal

	REQUIRE(device.seek(-1, Elv::Io::SeekOrigin::CUR) == 0);
	CHECK(device.isValid());

	REQUIRE(device.seek(-500, Elv::Io::SeekOrigin::CUR) == 0);
	CHECK_FALSE(device.isValid());

	REQUIRE(device.seek(0, Elv::Io::SeekOrigin::SET) == 0);
	CHECK(device.isValid());

	REQUIRE(device.seek(1, Elv::Io::SeekOrigin::END) == 0);
	CHECK_FALSE(device.isValid());

	REQUIRE(device.seek(0, Elv::Io::SeekOrigin::SET) == 0);
	CHECK(device.isValid());
}

TEST_CASE("The shared chunked buffer answers the same question", "[io][device]")
{
	Euph::Io::SharedChunkedArrayBuffer<> device;
	REQUIRE(device.isValid());
	REQUIRE(device.seek(4096, Elv::Io::SeekOrigin::SET) == 0);
	CHECK_FALSE(device.isValid());
	REQUIRE(device.seek(0, Elv::Io::SeekOrigin::SET) == 0);
	CHECK(device.isValid());
}

TEST_CASE("A flexible array buffer validates its cursor after growth", "[io][device]")
{
	Euph::Io::FlexibleArrayBuffer device;
	REQUIRE(device.isValid());

	const std::vector<char> payload(300, 'y');
	REQUIRE(device.write(payload.data(), 1, payload.size()) == payload.size());
	CHECK(device.size() == payload.size());
	CHECK(device.isValid());

	REQUIRE(device.seek(0, Elv::Io::SeekOrigin::END) == 0);
	REQUIRE(device.seek(1, Elv::Io::SeekOrigin::CUR) == 0);
	CHECK_FALSE(device.isValid());
}
