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
#include "../../KaldiD3DCommon/D3DFeatureLevel.hpp"
#include "support/NullDevice.hpp"
#include <KaldiVK/KaldiVulkanDevice.hpp>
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
	// HAL 1.3's tessellation flag is false here like every other capability.
	CHECK_FALSE(capabilities.supportsTessellation);
}

TEST_CASE("Default-constructed capability snapshots use portable fallbacks", "[kaldi][capabilities]")
{
	// Deliberately default-initialized rather than value-initialized: a backend that forgets to
	// probe a field must still see the zero/false fallback, never indeterminate bytes.
	Kld::HalCapabilities capabilities;
	CHECK(capabilities.version.major == 1);
	CHECK(capabilities.version.minor == 0);
	CHECK(capabilities.maxTexture2DSize == 0);
	CHECK(capabilities.maxSamples == 0);
	CHECK(capabilities.maxFramesInFlight == 0);
	CHECK(capabilities.compressedFormats == 0);
	CHECK_FALSE(capabilities.supportsCompute);
	CHECK_FALSE(capabilities.supportsIndirectDraw);
	CHECK_FALSE(capabilities.supportsQueries);
	CHECK_FALSE(capabilities.supportsReadback);
	CHECK_FALSE(capabilities.supportsStorageResources);
	CHECK_FALSE(capabilities.supportsMultisampleResolve);
	CHECK_FALSE(capabilities.supportsExplicitSwapchains);
	CHECK_FALSE(capabilities.supportsTessellation);
	CHECK(capabilities.clipSpaceYAxis == Kld::ClipSpaceYAxis::Up);
}

TEST_CASE("The HAL 1.3 additions are additive only", "[kaldi][capabilities]")
{
	CHECK(Kld::KaldiHalVersion1_3.major == 1);
	CHECK(Kld::KaldiHalVersion1_3.minor == 3);
	// A 1.3 backend still reads as "at least 1.0/1.1/1.2" to every version comparison.
	CHECK(Kld::KaldiHalVersion1_3.major == Kld::KaldiHalVersion1_2.major);
	CHECK(Kld::KaldiHalVersion1_3.minor > Kld::KaldiHalVersion1_2.minor);
}

TEST_CASE("The HAL 1.4 additions are additive only", "[kaldi][capabilities]")
{
	CHECK(Kld::KaldiHalVersion1_4.major == 1);
	CHECK(Kld::KaldiHalVersion1_4.minor == 4);
	CHECK(Kld::KaldiHalVersion1_4.patch == 0);
	// A 1.4 backend still reads as "at least 1.0..1.3" to every version comparison.
	CHECK(Kld::KaldiHalVersion1_4.major == Kld::KaldiHalVersion1_3.major);
	CHECK(Kld::KaldiHalVersion1_4.minor > Kld::KaldiHalVersion1_3.minor);
	// Zero-initialised capabilities keep the 8-bit defaults: no format reported, no ten-bit storage.
	const Kld::HalCapabilities capabilities = Kld::halCapabilitiesNone();
	CHECK(capabilities.presentationFormat == Kld::TextureFormat::INVALID);
	CHECK_FALSE(capabilities.supportsTenBitStorageImage);
}

TEST_CASE("The HAL 1.5 timestamp and GPU memory telemetry additions are additive", "[kaldi][capabilities]")
{
	CHECK(Kld::KaldiHalVersion1_5.major == 1);
	CHECK(Kld::KaldiHalVersion1_5.minor == 5);
	CHECK(Kld::KaldiHalVersion1_5.patch == 0);
	CHECK(Kld::KaldiHalVersion1_5.major == Kld::KaldiHalVersion1_4.major);
	CHECK(Kld::KaldiHalVersion1_5.minor > Kld::KaldiHalVersion1_4.minor);

	const Kld::HalCapabilities detached = Kld::halCapabilitiesNone();
	CHECK(detached.timestampPeriodNs == 0.0f);
	CHECK(Kld::timestampTicksToNanoseconds(1000, 0.0f) == 0.0);
	CHECK(Kld::timestampTicksToNanoseconds(400, 2.5f) == 1000.0);

	const Kld::GpuMemoryTelemetry emptyTelemetry {};
	CHECK(emptyTelemetry.budgetBytes == 0);
	CHECK(emptyTelemetry.usageBytes == 0);
	CHECK(emptyTelemetry.deviceLocalAllocatedBytes == 0);
	CHECK(emptyTelemetry.deviceLocalBlockBytes == 0);
	CHECK_FALSE(emptyTelemetry.budgetAvailable);

	UnitTests::Support::NullDevice nullDevice;
	const Kld::GpuMemoryTelemetry nullMem = nullDevice.queryMemoryTelemetry();
	CHECK_FALSE(nullMem.budgetAvailable);
	CHECK(nullMem.budgetBytes == 0);

	Vk::Device detachedVk;
	const Kld::GpuMemoryTelemetry vkMem = detachedVk.queryMemoryTelemetry();
	CHECK_FALSE(vkMem.budgetAvailable);
	CHECK(vkMem.deviceLocalBlockBytes == 0);
}

TEST_CASE("Present mode flags, DeviceLost status, creation defaults, and diagnostic breadcrumbs", "[kaldi][capabilities]")
{
	const Kld::HalCapabilities detached = Kld::halCapabilitiesNone();
	CHECK(detached.supportedPresentModes == Kld::PresentModeFlagNone);
	CHECK_FALSE(Kld::supportsPresentMode(detached.supportedPresentModes, Kld::PresentMode::Fifo));

	const uint32_t mask = Kld::PresentModeFlagFifo | Kld::PresentModeFlagMailbox;
	CHECK(Kld::supportsPresentMode(mask, Kld::PresentMode::Fifo));
	CHECK(Kld::supportsPresentMode(mask, Kld::PresentMode::Mailbox));
	CHECK_FALSE(Kld::supportsPresentMode(mask, Kld::PresentMode::Immediate));

	const Kld::HalStatus lost { Kld::HalStatusCode::DeviceLost, "device lost" };
	CHECK_FALSE(lost.ok());
	CHECK(lost.code == Kld::HalStatusCode::DeviceLost);
	CHECK(lost.code != Kld::HalStatusCode::BackendError);

	const MhRenderingDeviceCreationInfo defaults {};
	CHECK(defaults.presentMode == 0);
	CHECK(defaults.maxFramesInFlight == 0);

	UnitTests::Support::NullDevice nullDevice;
	CHECK(std::strcmp(nullDevice.lastDiagnosticBreadcrumb(), "") == 0);

	Vk::Device detachedVk;
	CHECK(std::strcmp(detachedVk.lastDiagnosticBreadcrumb(), "") == 0);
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

/**
 * @brief A command is a plain aggregate: default-constructible and trivially copyable.
 *
 * The union makes this easy to break: a default member initialiser on a *second* union member
 * deletes `GfxOp`'s default constructor, and the breakage only shows up at a caller that
 * declares `Kld::GfxOp command;`. Pinning it here keeps the VM-style API usable.
 */
static_assert(std::is_default_constructible<Kld::GfxOp>::value,
	      "a caller must be able to declare a command and fill it in");
static_assert(std::is_trivially_copyable<Kld::GfxOp>::value,
	      "commands are copied into and out of command buffers");

TEST_CASE("A command is a plain aggregate the caller can fill in", "[kaldi][capabilities]")
{
	Kld::GfxOp command {};
	command.opcode = Kld::Opcode::DrawPatches;
	command.opt.opDrawPatches.patchCount = 3;
	command.opt.opDrawPatches.controlPoints = 4;
	CHECK(command.opcode == Kld::Opcode::DrawPatches);
	CHECK(command.opt.opDrawPatches.patchCount == 3);
	// The newest payloads zero their optional fields through the aggregate initialiser, not
	// through a default member initialiser (see the static_assert above).
	CHECK(command.opt.opDrawPatches.indexBuffer == 0);
	Kld::GfxOp tiled {};
	CHECK_FALSE(tiled.opt.opCreateTexture2D.tiled);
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

TEST_CASE("No feature is inexpressible any more", "[hal][feature]")
{
	// This case used to name the survivors. There are none: the last one was
	// `TargetIndependentRaster`, which needed a device-creation flag rather than a command, and
	// now has one on `MhRenderingDeviceCreationInfo`. The loop stays because it is the assertion
	// that keeps it that way - a row that regresses to inexpressible fails here.
	std::size_t expressible = 0;
	for (std::size_t index = 0; index < D3D::featureCount(); ++index) {
		const auto feature = static_cast<D3D::Feature>(index);
		INFO("feature " << D3D::featureName(feature));
		CHECK(D3D::canExpress(feature));
		expressible += D3D::canExpress(feature) ? 1u : 0u;
	}
	CHECK(expressible == D3D::featureCount());
}

TEST_CASE("The feature reduction distinguishes HAL, level, device and backend", "[hal][feature]")
{
	using D3D::FeatureStatus;
	const D3D::FeatureLevel modern = D3D::FeatureLevel::Level11_1;

	// Expressible, device has it, level has it, executor runs it: use it.
	CHECK(D3D::reportFeature(modern, D3D::Feature::ComputeShaders, true, true, true).status
	      == FeatureStatus::Supported);
	// Expressible, level below it: the device class is the reason, so the row names the level.
	const D3D::FeatureReport below = D3D::reportFeature(D3D::FeatureLevel::Level10_0,
							   D3D::Feature::ComputeShaders, true, true,
							   true);
	CHECK(below.status == FeatureStatus::RequiresHigherLevel);
	CHECK(below.required == D3D::FeatureLevel::Level11_0);
	// Expressible, level has it, device refuses: a quirk, not a class.
	CHECK(D3D::reportFeature(modern, D3D::Feature::ComputeShaders, true, false, true).status
	      == FeatureStatus::UnsupportedByDevice);
	// Expressible, device and level are fine, this executor has no handler yet.
	const D3D::FeatureReport pending =
		D3D::reportFeature(modern, D3D::Feature::ComputeShaders, true, true, false);
	CHECK(pending.status == FeatureStatus::BackendPending);
	CHECK(pending.required == D3D::FeatureLevel::Level11_0);
	// Not expressible wins over every device, level and backend answer.
	CHECK(D3D::reportFeature(D3D::FeatureLevel::Level12_2, D3D::Feature::Tessellation, false,
				 false, false)
		      .status
	      == FeatureStatus::NotExpressible);
	// An unknown level is reported as needing one rather than as supported.
	CHECK(D3D::reportFeature(D3D::FeatureLevel::Unknown, D3D::Feature::ComputeShaders, true,
				 true, true)
		      .status
	      == FeatureStatus::RequiresHigherLevel);
	// A device that is too old is "too old" even when the executor is also missing: the hardware
	// fact is the more useful answer, so the level and device checks come first.
	CHECK(D3D::reportFeature(D3D::FeatureLevel::Level10_0, D3D::Feature::ComputeShaders, true,
				 true, false)
		      .status
	      == FeatureStatus::RequiresHigherLevel);

	// The four-argument form is the same reduction with a backend that handles everything.
	CHECK(D3D::reportFeature(modern, D3D::Feature::ComputeShaders, true, true).status
	      == FeatureStatus::Supported);

	CHECK(D3D::featureStatusName(FeatureStatus::NotExpressible)
	      == std::string_view("notExpressible"));
	CHECK(D3D::featureStatusName(FeatureStatus::RequiresHigherLevel)
	      == std::string_view("requiresHigherLevel"));
	CHECK(D3D::featureStatusName(FeatureStatus::BackendPending)
	      == std::string_view("backendPending"));
}

TEST_CASE("A backend-pending feature is not reported as supported", "[hal][feature]")
{
	// `FeatureTable::pending()` is what a caller uses to tell "my backend cannot do this yet"
	// from "my hardware cannot do this at all", so the two predicates must not overlap.
	D3D::FeatureTable table;
	table.fill(D3D::FeatureStatus::NotExpressible);
	table.rows[static_cast<std::size_t>(D3D::Feature::TiledResources)] =
		D3D::reportFeature(D3D::FeatureLevel::Level12_2, D3D::Feature::TiledResources, true,
				   true, false);
	CHECK(table.pending(D3D::Feature::TiledResources));
	CHECK_FALSE(table.supports(D3D::Feature::TiledResources));
	CHECK_FALSE(table.pending(D3D::Feature::MeshShaders));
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
