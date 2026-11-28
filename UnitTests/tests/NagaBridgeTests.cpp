/**
 * @file NagaBridgeTests.cpp
 * @brief Exercises the Naga C ABI exactly as a C caller does.
 *
 * `ShaderCompileTests.cpp` covers Lotte's wrapper; this file covers the contract
 * underneath it: the header's status codes, the SPIR-V header of the produced
 * module, the ownership rules of the two free functions and the diagnostics of
 * the failure paths. A regression here would be invisible from Lotte (whose
 * wrapper turns every status into an exception), which is why the bridge has its
 * own tests.
 */
#include <catch2/catch_test_macros.hpp>
#include <NagaBridge.h>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace {

/** @brief SPIR-V magic number from the Khronos specification. */
constexpr uint32_t spirvMagic = 0x07230203u;

/** @brief A complete WGSL vertex module with an explicit entry point. */
constexpr std::string_view wgslVertex = R"(
@vertex
fn main(@location(0) position: vec2<f32>) -> @builtin(position) vec4<f32> {
    return vec4<f32>(position, 0.0, 1.0);
}
)";

/** @brief Compiles one WGSL source through the raw ABI. */
NagaBridgeResult compileWgsl(std::string_view source, uint32_t stage,
							 const char* entryPoint = "main",
							 uint32_t flags = 0)
{
	NagaBridgeCompileRequest request{};
	request.source = source.data();
	request.sourceLength = source.size();
	request.fileName = "naga_bridge_test.wgsl";
	request.entryPoint = entryPoint;
	request.language = NAGA_BRIDGE_LANGUAGE_WGSL;
	request.stage = stage;
	request.flags = flags;
	return naga_bridge_compile(&request);
}

/** @brief Takes the words out of a successful result and releases them. */
std::vector<uint32_t> takeWords(NagaBridgeResult& result)
{
	REQUIRE(result.status == NAGA_BRIDGE_STATUS_OK);
	REQUIRE(result.words != nullptr);
	REQUIRE(result.message == nullptr);
	std::vector<uint32_t> words(result.words, result.words + result.wordCount);
	naga_bridge_free_words(result.words, result.wordCount);
	result.words = nullptr;
	result.wordCount = 0;
	return words;
}

/** @brief Takes the diagnostic out of a failed result and releases it. */
std::string takeMessage(NagaBridgeResult& result)
{
	REQUIRE(result.status != NAGA_BRIDGE_STATUS_OK);
	REQUIRE(result.message != nullptr);
	std::string message(result.message);
	naga_bridge_free_string(result.message);
	result.message = nullptr;
	return message;
}

} // namespace

TEST_CASE("the bridge reports a stable ABI revision and its Naga version", "[naga][abi]")
{
	CHECK(naga_bridge_abi_version() == NAGA_BRIDGE_ABI_VERSION);
	const char* version = naga_bridge_version();
	REQUIRE(version != nullptr);
	CHECK(std::strstr(version, "naga-bridge") != nullptr);
	CHECK(std::strstr(version, "Naga") != nullptr);
}

TEST_CASE("the bridge compiles WGSL to Vulkan SPIR-V 1.0", "[naga][abi]")
{
	NagaBridgeResult result = compileWgsl(wgslVertex, NAGA_BRIDGE_STAGE_VERTEX);
	const std::vector<uint32_t> words = takeWords(result);

	REQUIRE(words.size() > 5);
	CHECK(words[0] == spirvMagic);
	// Header word 1 is `0 | major << 16 | minor << 8`: SPIR-V 1.0, exactly.
	CHECK((words[1] >> 16) == 1u);
	CHECK((words[1] & 0x0000ff00u) == 0u);
	// Header word 4 is the instruction schema, which is always 0.
	CHECK(words[4] == 0u);
}

TEST_CASE("the bridge refuses a stage that does not match the entry point", "[naga][abi]")
{
	NagaBridgeResult result = compileWgsl(wgslVertex, NAGA_BRIDGE_STAGE_FRAGMENT);
	CHECK(result.status == NAGA_BRIDGE_STATUS_ENTRY_POINT_ERROR);
	CHECK(takeMessage(result).find("vertex") != std::string::npos);
}

TEST_CASE("the bridge reports a missing entry point", "[naga][abi]")
{
	NagaBridgeResult result = compileWgsl(wgslVertex, NAGA_BRIDGE_STAGE_VERTEX, "absent");
	CHECK(result.status == NAGA_BRIDGE_STATUS_ENTRY_POINT_ERROR);
	CHECK(takeMessage(result).find("absent") != std::string::npos);
}

TEST_CASE("the bridge reports parse errors with Naga's diagnostic", "[naga][abi]")
{
	NagaBridgeResult result = compileWgsl("@vertex\nfn main() -> vec4<f32> { return nope(); }\n",
										  NAGA_BRIDGE_STAGE_VERTEX);
	CHECK(result.status == NAGA_BRIDGE_STATUS_PARSE_ERROR);
	CHECK_FALSE(takeMessage(result).empty());
}

TEST_CASE("the bridge rejects an unknown stage id and a null request", "[naga][abi]")
{
	NagaBridgeResult result = compileWgsl(wgslVertex, 99);
	CHECK(result.status == NAGA_BRIDGE_STATUS_INVALID_ARGUMENT);
	CHECK_FALSE(takeMessage(result).empty());

	NagaBridgeResult nullRequest = naga_bridge_compile(nullptr);
	CHECK(nullRequest.status == NAGA_BRIDGE_STATUS_INVALID_ARGUMENT);
	CHECK_FALSE(takeMessage(nullRequest).empty());
}

TEST_CASE("the bridge frees null payloads without touching them", "[naga][abi]")
{
	// Both free functions are documented to ignore null, and a double free of the
	// same pointer is undefined: this is the boundary each caller relies on.
	naga_bridge_free_words(nullptr, 0);
	naga_bridge_free_string(nullptr);
	SUCCEED();
}
