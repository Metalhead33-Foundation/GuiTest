/**
 * @file KaldiHalTests.cpp
 * @brief Verifies the portable pieces of `Kaldi/KldHal.hpp`.
 *
 * The per-backend probes need a live GL/Vulkan/D3D device, so they are exercised
 * by smoke programs rather than this suite. What *is* testable without an API
 * object is the contract every backend falls back to: the empty capability
 * snapshot, the version tag and the status helpers.
 */
#include <catch2/catch_test_macros.hpp>
#include <Kaldi/KldHal.hpp>
#include <Kaldi/KaldiOperation.hpp>
#include "../KaldiD3DCommon/D3DFeatureLevel.hpp"
#include <cstring>

static_assert(Kld::halCapabilitiesNone().maxTexture2DSize == 0,
	      "halCapabilitiesNone() must be usable in constant expressions");

TEST_CASE("Detached capability snapshots report no usable limits", "[kaldi][capabilities]")
{
	const Kld::HalCapabilities capabilities = Kld::halCapabilitiesNone();

	CHECK(capabilities.version.major == Kld::KaldiHalVersion1_0.major);
	CHECK(capabilities.version.minor == Kld::KaldiHalVersion1_0.minor);
	CHECK(capabilities.version.patch == Kld::KaldiHalVersion1_0.patch);

	CHECK(capabilities.maxTexture1DSize == 0);
	CHECK(capabilities.maxTexture2DSize == 0);
	CHECK(capabilities.maxTexture3DSize == 0);
	CHECK(capabilities.maxTextureArrayLayers == 0);
	CHECK(capabilities.maxCubeMapSize == 0);
	CHECK(capabilities.maxSamples == 0);
	CHECK(capabilities.maxColorAttachments == 0);
	CHECK(capabilities.maxVertexAttributes == 0);
	CHECK(capabilities.maxVertexBuffers == 0);
	CHECK(capabilities.maxSampledTextureBindings == 0);
	CHECK(capabilities.maxSamplerBindings == 0);
	CHECK(capabilities.maxUniformBufferBindings == 0);
	CHECK(capabilities.maxStorageBufferBindings == 0);
	CHECK(capabilities.maxStorageImageBindings == 0);
	CHECK(capabilities.maxFramesInFlight == 0);

	CHECK_FALSE(capabilities.supportsCompute);
	CHECK_FALSE(capabilities.supportsIndirectDraw);
	CHECK_FALSE(capabilities.supportsQueries);
	CHECK_FALSE(capabilities.supportsDebugLabels);
	CHECK_FALSE(capabilities.supportsTextureCompression);
	CHECK_FALSE(capabilities.supportsReadback);
	CHECK_FALSE(capabilities.supportsStorageResources);
	CHECK_FALSE(capabilities.supportsMultisampleResolve);
	CHECK_FALSE(capabilities.supportsExplicitSwapchains);
	// The zero value of the HAL 1.2 field is the OpenGL/Direct3D convention, so a
	// consumer that never sees a probed device keeps the pre-1.2 assumption.
	CHECK(capabilities.clipSpaceYAxis == Kld::ClipSpaceYAxis::Up);

	CHECK(Kld::kDefaultMaxFramesInFlight > 0);
}

TEST_CASE("The HAL 1.2 additions are additive only", "[kaldi][capabilities]")
{
	CHECK(Kld::KaldiHalVersion1_2.major == 1);
	CHECK(Kld::KaldiHalVersion1_2.minor == 2);
	CHECK(Kld::KaldiHalVersion1_2.patch == 0);
	// Reading "at least 1.0"/"at least 1.1" must stay true for a 1.2 backend.
	CHECK(Kld::KaldiHalVersion1_2.major == Kld::KaldiHalVersion1_1.major);
	CHECK(Kld::KaldiHalVersion1_2.minor > Kld::KaldiHalVersion1_1.minor);

	// The two conventions are distinct values so a switch over them is exhaustive.
	CHECK(Kld::ClipSpaceYAxis::Up != Kld::ClipSpaceYAxis::Down);
}

TEST_CASE("The HAL 1.1 additions are additive only", "[kaldi][capabilities]")
{
	CHECK(Kld::KaldiHalVersion1_1.major == 1);
	CHECK(Kld::KaldiHalVersion1_1.minor == 1);
	CHECK(Kld::KaldiHalVersion1_1.patch == 0);
	// 1.1 must be readable as "at least 1.0" by anyone comparing versions.
	CHECK(Kld::KaldiHalVersion1_1.major == Kld::KaldiHalVersion1_0.major);
	CHECK(Kld::KaldiHalVersion1_1.minor > Kld::KaldiHalVersion1_0.minor);

	// Backend-owned handles live above every caller allocation, and above the two
	// reserved default handles.
	CHECK(Kld::BackendHandleBase > Kld::DefaultFramebuffer);
	CHECK(Kld::BackendHandleBase > Kld::DefaultSwapchain);
	CHECK(Kld::BackendHandleBase == 0x80000000u);
}

TEST_CASE("HalStatus distinguishes success from failure", "[kaldi][capabilities]")
{
	const Kld::HalStatus ok = Kld::HalOk;
	CHECK(ok.ok());
	CHECK(ok.code == Kld::HalStatusCode::Succeeded);
	CHECK(ok.message == nullptr);

	const Kld::HalStatus failed { Kld::HalStatusCode::InvalidCommand, "bad command" };
	CHECK_FALSE(failed.ok());
	CHECK(failed.code == Kld::HalStatusCode::InvalidCommand);
	REQUIRE(failed.message != nullptr);
	CHECK(std::strcmp(failed.message, "bad command") == 0);
}

TEST_CASE("Every HAL feature has a row that says what it needs", "[hal][feature]")
{
	// The definition table is the only place that knows whether Kaldi can *ask* for a feature, so
	// a feature it forgets would answer "not expressible" by accident. This walks the enum and
	// requires every row to name a level.
	for (std::size_t index = 0; index < D3D::featureCount(); ++index) {
		const auto feature = static_cast<D3D::Feature>(index);
		INFO("feature " << D3D::featureName(feature));
		CHECK(D3D::isKnownFeatureLevel(D3D::featureRequiredLevel(feature)));
		CHECK(D3D::featureName(feature) != std::string_view("unknown"));
	}

	// The levels themselves are the Direct3D names, and they compare as classes.
	CHECK(D3D::featureLevelName(D3D::FeatureLevel::Level11_1) == std::string_view("11_1"));
	CHECK(D3D::featureLevelName(D3D::FeatureLevel::Level12_2) == std::string_view("12_2"));
	CHECK(D3D::featureLevelName(D3D::FeatureLevel::Unknown) == std::string_view("unknown"));
	CHECK(D3D::FeatureLevel::Level11_1 > D3D::FeatureLevel::Level11_0);
	CHECK_FALSE(D3D::isKnownFeatureLevel(D3D::FeatureLevel::Unknown));
}

TEST_CASE("Tessellation is expressible now, and the HAL says how", "[hal][feature]")
{
	// This case used to pin the opposite. It flipped when the HAL grew `OpDrawPatches`: the hull
	// and domain stages had existed all along, but without a patch-list topology there was
	// nothing for them to run on, so the honest answer was "Kaldi cannot ask for this".
	CHECK(D3D::canExpress(D3D::Feature::Tessellation));
	const D3D::FeatureReport report = D3D::reportFeature(D3D::FeatureLevel::Level12_2,
							    D3D::Feature::Tessellation,
							    D3D::canExpress(D3D::Feature::Tessellation),
							    true);
	CHECK(report.status == D3D::FeatureStatus::Supported);
	// On a 10_1 device the same feature is a hardware class, not a HAL gap: that distinction is
	// the whole point of the four-way answer.
	const D3D::FeatureReport old = D3D::reportFeature(D3D::FeatureLevel::Level10_1,
							  D3D::Feature::Tessellation,
							  D3D::canExpress(D3D::Feature::Tessellation), true);
	CHECK(old.status == D3D::FeatureStatus::RequiresHigherLevel);
	CHECK(old.required == D3D::FeatureLevel::Level11_0);
}

TEST_CASE("Only the features the HAL still cannot ask for are inexpressible", "[hal][feature]")
{
	// The list is meant to shrink to nothing. Naming the survivors - and asserting the count - is
	// what stops a row drifting back to "not expressible" because nobody noticed it was missing.
	const D3D::Feature stillMissing[] = {
		D3D::Feature::TargetIndependentRaster, // needs a device-creation flag, not a command
		D3D::Feature::TiledResources,          // needs sparse resource creation
		D3D::Feature::SamplerFeedback,         // needs feedback maps on every sampled image
		D3D::Feature::ResourceBindingTier3     // needs unbounded descriptor arrays
	};
	std::size_t expressible = 0;
	for (std::size_t index = 0; index < D3D::featureCount(); ++index) {
		const auto feature = static_cast<D3D::Feature>(index);
		INFO("feature " << D3D::featureName(feature));
		bool expected = true;
		for (const D3D::Feature missing : stillMissing) {
			expected = expected && feature != missing;
		}
		CHECK(D3D::canExpress(feature) == expected);
		expressible += D3D::canExpress(feature) ? 1u : 0u;
	}
	CHECK(expressible == D3D::featureCount() - 4);
}

TEST_CASE("The feature reduction distinguishes level from device from HAL", "[hal][feature]")
{
	using D3D::FeatureStatus;
	const D3D::FeatureLevel modern = D3D::FeatureLevel::Level11_1;

	// Expressible, device has it, level has it: use it.
	CHECK(D3D::reportFeature(modern, D3D::Feature::ComputeShaders, true, true).status
	      == FeatureStatus::Supported);
	// Expressible, level below it: the device class is the reason, so the row names the level.
	const D3D::FeatureReport below = D3D::reportFeature(D3D::FeatureLevel::Level10_0,
							   D3D::Feature::ComputeShaders, true, true);
	CHECK(below.status == FeatureStatus::RequiresHigherLevel);
	CHECK(below.required == D3D::FeatureLevel::Level11_0);
	// Expressible, level has it, device refuses: a quirk, not a class.
	CHECK(D3D::reportFeature(modern, D3D::Feature::ComputeShaders, true, false).status
	      == FeatureStatus::UnsupportedByDevice);
	// Not expressible wins over every device and level answer.
	CHECK(D3D::reportFeature(D3D::FeatureLevel::Level12_2, D3D::Feature::Tessellation, false,
				 false)
		      .status
	      == FeatureStatus::NotExpressible);
	// An unknown level is reported as needing one rather than as supported.
	CHECK(D3D::reportFeature(D3D::FeatureLevel::Unknown, D3D::Feature::ComputeShaders, true,
				 true)
		      .status
	      == FeatureStatus::RequiresHigherLevel);

	CHECK(D3D::featureStatusName(FeatureStatus::NotExpressible)
	      == std::string_view("notExpressible"));
	CHECK(D3D::featureStatusName(FeatureStatus::RequiresHigherLevel)
	      == std::string_view("requiresHigherLevel"));
}

TEST_CASE("A capability report defaults to knowing nothing", "[hal][feature]")
{
	// `halCapabilitiesNone()` is what a backend returns before it has asked a device anything, and
	// the honest answer there is not "supported": a caller must not read an unfilled report as a
	// promise. The struct stays trivially copyable for the dlopen ABI, and it carries no feature
	// level - that vocabulary belongs to the Direct3D module, not to the HAL.
	static_assert(std::is_trivially_copyable<Kld::HalCapabilities>::value,
		      "the capability report crosses the dlopen ABI");
	const Kld::HalCapabilities none = Kld::halCapabilitiesNone();
	CHECK(none.maxTexture2DSize == 0);
	CHECK_FALSE(none.supportsCompute);

	// The Direct3D table's own default is "never try it", not "supported".
	D3D::FeatureTable table;
	table.fill(D3D::FeatureStatus::NotExpressible);
	CHECK_FALSE(table.supports(D3D::Feature::ComputeShaders));
	CHECK(table[D3D::Feature::Tessellation].status == D3D::FeatureStatus::NotExpressible);
}
