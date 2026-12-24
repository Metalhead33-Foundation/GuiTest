#ifndef D3DFEATURELEVEL_HPP
#define D3DFEATURELEVEL_HPP
/**
 * @file D3DFeatureLevel.hpp
 * @brief Direct3D feature levels and what each one buys, for the two D3D backends.
 *
 * This is **Direct3D vocabulary** and lives here, in the module that exists to hold the code
 * Direct3D 11 and Direct3D 12 share, rather than in `Kaldi/` - the HAL is backend-agnostic and
 * numbers nothing. A Vulkan or OpenGL renderer never sees these types; a caller that knows it is
 * driving `KaldiD3D11`/`KaldiD3D12` includes this header to read the level and the per-feature
 * report.
 *
 * A single number is not enough to plan a fallback, because three different things hide behind
 * "this feature is missing":
 *
 * | Status | Means | What a caller does |
 * |---|---|---|
 * | `Supported` | The device has it *and* the HAL can express it | Use it |
 * | `BackendPending` | Expressible and the device has it, but *this* backend cannot execute it yet | Do not use it yet |
 * | `RequiresHigherLevel` | Expressible; this device's level is below it | Take the fallback |
 * | `UnsupportedByDevice` | The level promises it, the live device refuses it | Take the fallback |
 * | `NotExpressible` | No HAL command can ask for it, at any level | Never try it |
 *
 * The fourth and fifth differ by *whose* gap it is: a device quirk versus a missing command in
 * `Kaldi/KaldiOperation.hpp`. `BackendPending` is the third possibility and the one that keeps
 * `Supported` truthful while the executors land one command at a time: the command exists in the
 * vocabulary, the device has the hardware, and the backend in hand simply does not handle the
 * opcode yet. Saying `Supported` there would be a promise the backend breaks on the first draw.
 * Tessellation is the classic example of the *other* direction: `ShaderStage` names the hull and
 * domain stages, but before `OpDrawPatches` existed every draw was `OpDrawTriangles`/
 * `OpDrawLines`, so there was no patch-list topology to run a tessellator on.
 *
 * @section d3d_feature_table The expressibility column
 *
 * `canExpress()` answers from one `inline constexpr` table below, and each `false` row names the
 * command it would need. When that command lands in `KaldiOperation.hpp`, the flag flips in one
 * place and both backends follow.
 */
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace D3D {

/**
 * @brief The feature classes this HAL can talk about, ordered as Direct3D numbers them.
 *
 * `Level9_3` is the floor because it is the last level before geometry shaders; a backend that
 * cannot even promise that reports @ref FeatureLevel::Unknown.
 */
enum class FeatureLevel : std::uint8_t {
	Unknown = 0, /**< The backend could not determine a level. */
	Level9_3,    /**< No shaders beyond vertex/fragment. */
	Level10_0,   /**< Geometry shaders, stream out, texture arrays, SM 4.0, 8K textures. */
	Level10_1,   /**< SM 4.1, cubemap arrays, wider MSAA. */
	Level11_0,   /**< Hull/domain stages, compute (CS 5.0), 16K textures, BC6H/BC7. */
	Level11_1,   /**< Logical blend ops, UAVs at every stage, constant-buffer offsetting. */
	Level12_0,   /**< Tiled resources, typed UAV loads for more formats, binding tier 2. */
	Level12_1,   /**< Conservative rasterization, rasterizer-ordered views, SM 6.0. */
	Level12_2,   /**< DirectX 12 Ultimate: mesh shaders, ray tracing, VRS, sampler feedback. */
	Count        /**< Number of levels, for tables. */
};

/**
 * @brief The features this HAL reports on.
 *
 * The union of what the Direct3D 11 and 12 levels promise, filtered to what Kaldi could plausibly
 * express - plus the rows it cannot express, because those are exactly the ones a caller must be
 * able to read as @ref FeatureStatus::NotExpressible rather than as "old hardware".
 */
enum class Feature : std::uint16_t {
	GeometryShaders,         /**< A geometry stage between vertex and fragment. */
	StreamOut,               /**< Transform feedback: vertex output written to a buffer. */
	AlphaToCoverage,         /**< Deriving sample coverage from the fragment's alpha. */
	TextureArrays,           /**< Layered 2D textures sampled as an array. */
	CubemapArrays,           /**< Arrays of cube maps. */
	LargeTextures8K,         /**< 8192-texel 2D textures. */
	LargeTextures16K,        /**< 16384-texel 2D textures. */
	MultisampledTextures,    /**< Sampling and resolving multisampled images. */
	ExtendedSampleCounts,    /**< More than 4x MSAA on render targets. */
	TwoSidedStencil,         /**< Separate front and back stencil state. */
	GeneralRenderTargets,    /**< Arbitrary format combinations as render targets. */
	Bc4Bc5,                  /**< BC4/BC5 single- and two-channel compressed textures. */
	Bc6hBc7,                 /**< BC6H/BC7 compressed textures. */
	FullFloatFormats,        /**< 16- and 32-bit float targets, including blending. */
	ExtendedPixelFormats,    /**< The 11_0 format additions. */
	Tessellation,            /**< Hull/domain stages driven by a patch-list draw. */
	ComputeShaders,          /**< A compute stage and dispatch. */
	IndirectDraw,            /**< Draw arguments read from a buffer. */
	StorageResources,        /**< Storage buffers and storage images. */
	UavEveryStage,           /**< UAV binding at vertex/geometry/hull/domain. */
	UavOnlyRendering,        /**< Rasterizing with a forced sample count and no render target. */
	ConstantBufferOffsetting,/**< Binding a constant buffer at a byte offset. */
	LogicalBlendOps,         /**< AND/OR/XOR/NOT blend operations. */
	TargetIndependentRaster, /**< Rasterization independent of the render-target format. */
	TiledResources,          /**< Sparse and tiled textures. */
	TypedUavLoadAdditional,  /**< Typed UAV loads beyond the 11_0 format set. */
	ConservativeRaster,      /**< Conservative rasterization tiers. */
	RasterizerOrderedViews,  /**< Rasterizer-ordered UAV access. */
	MeshShaders,             /**< Mesh and amplification stages. */
	VariableRateShading,     /**< Per-image or per-primitive shading rate. */
	SamplerFeedback,         /**< Sampler feedback maps. */
	ResourceBindingTier2,    /**< More descriptor slots than tier 1. */
	ResourceBindingTier3,    /**< Unbounded descriptor arrays. */
	Count                    /**< Number of features, for tables. */
};

/** @brief How one feature answers on this device. */
enum class FeatureStatus : std::uint8_t {
	Supported,           /**< The device has it and this HAL can express it. */
	RequiresHigherLevel, /**< Expressible, but this device's level is below it. */
	UnsupportedByDevice, /**< The level promises it, the live device refuses it. */
	NotExpressible,      /**< No HAL command can ask for it at any level. */
	/**
	 * @brief Expressible, high enough level, and the device has it - but this backend has no
	 *        executor for the command yet.
	 *
	 * The command landed in `KaldiOperation.hpp` (so `canExpress()` is true) and the level
	 * promises the hardware, yet the backend in hand does not translate the opcode. It is
	 * deliberately distinct from both neighbours: `Supported` would lie until the executor
	 * lands, and `NotExpressible` would stay a lie afterwards. A caller treats it exactly like
	 * `RequiresHigherLevel` - take the fallback - but the row says *whose* work is missing.
	 */
	BackendPending
};

/** @brief One row of the report. */
struct FeatureReport {
	/** @brief How the feature answers on this device. */
	FeatureStatus status = FeatureStatus::NotExpressible;
	/**
	 * @brief The level that provides it, when the answer is about levels.
	 *
	 * Meaningful for @ref FeatureStatus::RequiresHigherLevel (the level this device would need),
	 * and documentation for the other rows, where it records the level the feature belongs to.
	 */
	FeatureLevel required = FeatureLevel::Unknown;
};

/** @brief Every feature's answer, indexed by @ref Feature. */
struct FeatureTable {
	/** @brief One report per feature; the array is the whole table. */
	FeatureReport rows[static_cast<std::size_t>(Feature::Count)];

	/** @brief The report for @p feature, or a "not expressible" row when out of range. */
	const FeatureReport& operator[](Feature feature) const noexcept
	{
		const auto index = static_cast<std::size_t>(feature);
		// A default report rather than undefined behaviour: a caller that asks about a feature
		// this build does not know gets "never try it", which is the safe answer.
		static const FeatureReport kUnreported {};
		return index < static_cast<std::size_t>(Feature::Count) ? rows[index] : kUnreported;
	}

	/** @brief True when @p feature is @ref FeatureStatus::Supported. */
	bool supports(Feature feature) const noexcept
	{
		return (*this)[feature].status == FeatureStatus::Supported;
	}

	/**
	 * @brief True when @p feature is @ref FeatureStatus::BackendPending.
	 *
	 * The question a caller asks after `supports()` came back false: "is this my hardware, or
	 * the backend I happened to load?" A pending row is worth retrying on another backend; a
	 * `RequiresHigherLevel` one is not.
	 */
	bool pending(Feature feature) const noexcept
	{
		return (*this)[feature].status == FeatureStatus::BackendPending;
	}

	/** @brief Fills every row with @p status, used before a backend knows anything. */
	void fill(FeatureStatus status) noexcept
	{
		for (FeatureReport& row : rows) {
			row = FeatureReport { status, FeatureLevel::Unknown };
		}
	}
};

/** @brief True when @p level is a real level rather than `Unknown` and `Count`. */
inline constexpr bool isKnownFeatureLevel(FeatureLevel level) noexcept
{
	return level > FeatureLevel::Unknown && level < FeatureLevel::Count;
}

/** @brief How many features @ref Feature names; `Feature::Count` as an integer. */
std::size_t featureCount() noexcept;

/**
 * @brief True when a KALDI command can ask for @p feature at all.
 *
 * This is the question no device query answers, and the one that separates
 * @ref FeatureStatus::NotExpressible from @ref FeatureStatus::RequiresHigherLevel. It is
 * answered from one table in `KldFeatureLevel.hpp`, so every backend agrees about what this
 * HAL can ask for; a backend that *can* express something the table calls impossible is a
 * bug in the table, not a local exception.
 *
 * @param feature Feature to ask about.
 */
bool canExpress(Feature feature) noexcept;

/** @brief Stable name of a level, for logs and tests: `"11_1"`, `"12_2"`, `"unknown"`. */
std::string_view featureLevelName(FeatureLevel level) noexcept;

/** @brief Stable name of a feature, lower camel case: `"tessellation"`, `"bc6hBc7"`. */
std::string_view featureName(Feature feature) noexcept;

/** @brief Stable name of a status: `"supported"`, `"notExpressible"`, ... */
std::string_view featureStatusName(FeatureStatus status) noexcept;

/**
 * @brief The level a feature belongs to, as Direct3D defines the levels.
 * @param feature Feature to look up.
 * @return The first level that promises it; @ref FeatureLevel::Unknown for an out-of-range value.
 */
FeatureLevel featureRequiredLevel(Feature feature) noexcept;

/**
 * @brief The answer a backend gives for a feature it can express, given the device's level.
 *
 * Every backend reduces to this once it has decided two things it alone knows: the device's level,
 * and whether the HAL can express the feature at all. Keeping the reduction here is what stops the
 * four backends from inventing four different tri-state conventions.
 *
 * @param level Level the live device reports.
 * @param feature Feature being asked about.
 * @param expressible False when no HAL command can ask for @p feature.
 * @param deviceSupports False when the live device refused it despite the level.
 * @param backendExecutes False when this backend has no executor for the command yet.
 */
FeatureReport reportFeature(FeatureLevel level, Feature feature, bool expressible,
			    bool deviceSupports, bool backendExecutes) noexcept;

/**
 * @brief The same reduction for a backend that executes every command it can express.
 *
 * Equivalent to the five-argument form with `backendExecutes` set; kept because most call sites
 * are a backend asking about a command it does implement.
 *
 * @param level Level the live device reports.
 * @param feature Feature being asked about.
 * @param expressible False when no HAL command can ask for @p feature.
 * @param deviceSupports False when the live device refused it despite the level.
 */
FeatureReport reportFeature(FeatureLevel level, Feature feature, bool expressible,
			    bool deviceSupports) noexcept;

// ─────────────────────────────────────────────────────────────────────────────
// Implementation
//
// Kaldi is header-only, so every definition below is `inline` and the table is
// `inline constexpr`: any number of translation units can include this header and the linker
// collapses them into one copy. Nothing here may move into a .cpp - the module has no library,
// by design (`Kaldi.pri` and `Lotte.pro` both say so).
// ─────────────────────────────────────────────────────────────────────────────

namespace detail {

/** @brief One row of the definition table. */
struct FeatureInfo {
	/** @brief The feature this row describes. */
	Feature feature;
	/** @brief The level that first promises it. */
	FeatureLevel level;
	/** @brief True when a HAL command can ask for it at all. */
	bool expressible;
};

/**
 * @brief What each feature needs, and whether Kaldi can ask for it.
 *
 * Every `false` names the missing piece in its comment: a caller reading
 * @ref FeatureStatus::NotExpressible deserves to know what the HAL lacks rather than being told
 * to give up. When one of these gains a command, flip the flag in one place; the tests pin the
 * table.
 */
inline constexpr FeatureInfo kFeatures[] = {
	// 10_0.
	{ Feature::GeometryShaders, FeatureLevel::Level10_0, true }, // `ShaderStage::Geometry`
	{ Feature::StreamOut, FeatureLevel::Level10_0, true }, // `OpBeginStreamOutput`
	{ Feature::AlphaToCoverage, FeatureLevel::Level10_0, true }, // blend state field
	{ Feature::TextureArrays, FeatureLevel::Level10_0, true },
	{ Feature::LargeTextures8K, FeatureLevel::Level10_0, true },
	{ Feature::MultisampledTextures, FeatureLevel::Level10_0, true }, // `OpResolveImage2D`
	{ Feature::TwoSidedStencil, FeatureLevel::Level10_0, true },      // `front` and `back`
	{ Feature::GeneralRenderTargets, FeatureLevel::Level10_0, true },
	{ Feature::Bc4Bc5, FeatureLevel::Level10_0, true },
	{ Feature::FullFloatFormats, FeatureLevel::Level10_0, true },
	{ Feature::IndirectDraw, FeatureLevel::Level10_0, true },     // `OpDrawIndirect`
	// 10_1.
	{ Feature::CubemapArrays, FeatureLevel::Level10_1, true },
	{ Feature::ExtendedSampleCounts, FeatureLevel::Level10_1, true },
	// 11_0.
	{ Feature::LargeTextures16K, FeatureLevel::Level11_0, true },
	{ Feature::Bc6hBc7, FeatureLevel::Level11_0, true },
	{ Feature::ExtendedPixelFormats, FeatureLevel::Level11_0, true },
	{ Feature::Tessellation, FeatureLevel::Level11_0, true }, // stages and `OpDrawPatches`
	{ Feature::ComputeShaders, FeatureLevel::Level11_0, true },
	{ Feature::StorageResources, FeatureLevel::Level11_0, true }, // `OpBindStorageBuffer`
	// 11_1.
	{ Feature::UavEveryStage, FeatureLevel::Level11_1, true }, // bindings are stage-agnostic
	{ Feature::UavOnlyRendering, FeatureLevel::Level11_1, true }, // `forcedSampleCount`
	{ Feature::ConstantBufferOffsetting, FeatureLevel::Level11_1, true }, // offset and size
	{ Feature::LogicalBlendOps, FeatureLevel::Level11_1, true }, // `LogicalBlendOp`
	{ Feature::TargetIndependentRaster, FeatureLevel::Level11_1, true }, // creation flag
	// 12_0.
	{ Feature::TiledResources, FeatureLevel::Level12_0, true }, // `tiled` + `OpBindTile`
	{ Feature::TypedUavLoadAdditional, FeatureLevel::Level12_0, true },
	{ Feature::ResourceBindingTier2, FeatureLevel::Level12_0, true },
	// 12_1.
	{ Feature::ConservativeRaster, FeatureLevel::Level12_1, true }, // rasterizer state
	{ Feature::RasterizerOrderedViews, FeatureLevel::Level12_1, true }, // ordered flag
	// 12_2.
	{ Feature::MeshShaders, FeatureLevel::Level12_2, true }, // `Mesh` stage + `OpDispatchMesh`
	{ Feature::VariableRateShading, FeatureLevel::Level12_2, true }, // `ShadingRate`
	{ Feature::SamplerFeedback, FeatureLevel::Level12_2, true }, // `feedbackMap` on creation
	{ Feature::ResourceBindingTier3, FeatureLevel::Level12_2, true }, // binding `count == 0`
};

/** @brief The row for @p feature, or null when the table does not mention it. */
inline const FeatureInfo* findFeature(Feature feature) noexcept
{
	for (const FeatureInfo& row : kFeatures) {
		if (row.feature == feature) {
			return &row;
		}
	}
	return nullptr;
}

}

inline std::size_t featureCount() noexcept
{
	return static_cast<std::size_t>(Feature::Count);
}

inline bool canExpress(Feature feature) noexcept
{
	const detail::FeatureInfo* row = detail::findFeature(feature);
	// A feature the table forgets is one nothing can ask for; the tests assert the table is
	// complete, so this only guards a future addition that missed a row.
	return row != nullptr && row->expressible;
}

inline FeatureLevel featureRequiredLevel(Feature feature) noexcept
{
	const detail::FeatureInfo* row = detail::findFeature(feature);
	return row != nullptr ? row->level : FeatureLevel::Unknown;
}

inline FeatureReport reportFeature(FeatureLevel level, Feature feature, bool expressible,
				   bool deviceSupports, bool backendExecutes) noexcept
{
	if (!expressible) {
		return FeatureReport { FeatureStatus::NotExpressible, featureRequiredLevel(feature) };
	}
	const FeatureLevel required = featureRequiredLevel(feature);
	if (!isKnownFeatureLevel(level) || level < required) {
		return FeatureReport { FeatureStatus::RequiresHigherLevel, required };
	}
	if (!deviceSupports) {
		return FeatureReport { FeatureStatus::UnsupportedByDevice, required };
	}
	// The device and the HAL are both ready; only this executor is missing the command. Placed
	// after the level and device checks on purpose: a 10_1 device that also lacks the executor
	// is still "too old", and telling it "backend pending" would hide a hardware fact.
	if (!backendExecutes) {
		return FeatureReport { FeatureStatus::BackendPending, required };
	}
	return FeatureReport { FeatureStatus::Supported, required };
}

inline FeatureReport reportFeature(FeatureLevel level, Feature feature, bool expressible,
				   bool deviceSupports) noexcept
{
	return reportFeature(level, feature, expressible, deviceSupports, true);
}

inline std::string_view featureLevelName(FeatureLevel level) noexcept
{
	switch (level) {
		case FeatureLevel::Level9_3: return "9_3";
		case FeatureLevel::Level10_0: return "10_0";
		case FeatureLevel::Level10_1: return "10_1";
		case FeatureLevel::Level11_0: return "11_0";
		case FeatureLevel::Level11_1: return "11_1";
		case FeatureLevel::Level12_0: return "12_0";
		case FeatureLevel::Level12_1: return "12_1";
		case FeatureLevel::Level12_2: return "12_2";
		case FeatureLevel::Count: break;
		case FeatureLevel::Unknown: break;
	}
	return "unknown";
}

inline std::string_view featureName(Feature feature) noexcept
{
	switch (feature) {
		case Feature::GeometryShaders: return "geometryShaders";
		case Feature::StreamOut: return "streamOut";
		case Feature::AlphaToCoverage: return "alphaToCoverage";
		case Feature::TextureArrays: return "textureArrays";
		case Feature::CubemapArrays: return "cubemapArrays";
		case Feature::LargeTextures8K: return "largeTextures8K";
		case Feature::LargeTextures16K: return "largeTextures16K";
		case Feature::MultisampledTextures: return "multisampledTextures";
		case Feature::ExtendedSampleCounts: return "extendedSampleCounts";
		case Feature::TwoSidedStencil: return "twoSidedStencil";
		case Feature::GeneralRenderTargets: return "generalRenderTargets";
		case Feature::Bc4Bc5: return "bc4Bc5";
		case Feature::Bc6hBc7: return "bc6hBc7";
		case Feature::FullFloatFormats: return "fullFloatFormats";
		case Feature::ExtendedPixelFormats: return "extendedPixelFormats";
		case Feature::Tessellation: return "tessellation";
		case Feature::ComputeShaders: return "computeShaders";
		case Feature::IndirectDraw: return "indirectDraw";
		case Feature::StorageResources: return "storageResources";
		case Feature::UavEveryStage: return "uavEveryStage";
		case Feature::UavOnlyRendering: return "uavOnlyRendering";
		case Feature::ConstantBufferOffsetting: return "constantBufferOffsetting";
		case Feature::LogicalBlendOps: return "logicalBlendOps";
		case Feature::TargetIndependentRaster: return "targetIndependentRaster";
		case Feature::TiledResources: return "tiledResources";
		case Feature::TypedUavLoadAdditional: return "typedUavLoadAdditional";
		case Feature::ConservativeRaster: return "conservativeRaster";
		case Feature::RasterizerOrderedViews: return "rasterizerOrderedViews";
		case Feature::MeshShaders: return "meshShaders";
		case Feature::VariableRateShading: return "variableRateShading";
		case Feature::SamplerFeedback: return "samplerFeedback";
		case Feature::ResourceBindingTier2: return "resourceBindingTier2";
		case Feature::ResourceBindingTier3: return "resourceBindingTier3";
		case Feature::Count: break;
	}
	return "unknown";
}

inline std::string_view featureStatusName(FeatureStatus status) noexcept
{
	switch (status) {
		case FeatureStatus::Supported: return "supported";
		case FeatureStatus::RequiresHigherLevel: return "requiresHigherLevel";
		case FeatureStatus::UnsupportedByDevice: return "unsupportedByDevice";
		case FeatureStatus::NotExpressible: return "notExpressible";
		case FeatureStatus::BackendPending: return "backendPending";
	}
	return "unknown";
}

}
#endif // D3DFEATURELEVEL_HPP
