/**
 * @file NodeRegistry.cpp
 * @brief The node catalogue, its name tables and `validateGraph()`.
 */
#include "NodeRegistry.hpp"
#include <algorithm>
#include <unordered_map>

namespace Spirv::Graph {
namespace {

// The catalogue. A new node kind is a row here plus an enumerator in Graph.hpp.

// --- Original milestone (iv) ports ---
constexpr PortDeclaration kOutputInputs[] = {
	{"colour", PortType::Colour},
};
constexpr PortDeclaration kConstantOutputs[] = {
	{"value", PortType::Vec4},
};
constexpr PortDeclaration kTimeOutputs[] = {
	{"seconds", PortType::Float},
};
constexpr PortDeclaration kAddInputs[] = {
	{"a", PortType::Vec4},
	{"b", PortType::Vec4},
};
constexpr PortDeclaration kAddOutputs[] = {
	{"result", PortType::Vec4},
};
constexpr PortDeclaration kMultiplyInputs[] = {
	{"a", PortType::Vec4},
	{"b", PortType::Vec4},
};
constexpr PortDeclaration kMultiplyOutputs[] = {
	{"result", PortType::Vec4},
};
constexpr PortDeclaration kTextureSampleInputs[] = {
	{"texture", PortType::Texture2D},
	{"uv", PortType::Vec2},
};
constexpr PortDeclaration kTextureSampleOutputs[] = {
	{"colour", PortType::Vec4},
};

// --- Milestone (v) sink ---
constexpr PortDeclaration kSurfaceOutputInputs[] = {
	{"baseColour", PortType::Colour},
	{"metallic", PortType::Float},
	{"roughness", PortType::Float},
	{"normal", PortType::Vec3},
	{"emissive", PortType::Colour},
	{"occlusion", PortType::Float},
	{"alpha", PortType::Float},
	{"alphaCutoff", PortType::Float},
};

// --- Inputs, constants, parameters and resources ---
constexpr PortDeclaration kConstantFloatOutputs[] = {
	{"value", PortType::Float},
};
constexpr PortDeclaration kConstantVec2Outputs[] = {
	{"value", PortType::Vec2},
};
constexpr PortDeclaration kConstantVec3Outputs[] = {
	{"value", PortType::Vec3},
};
constexpr PortDeclaration kTexCoordOutputs[] = {
	{"uv0", PortType::Vec2},
	{"uv1", PortType::Vec2},
};
constexpr PortDeclaration kGeometryOutputs[] = {
	{"position", PortType::Vec3},
	{"normal", PortType::Vec3},
	{"tangent", PortType::Vec4},
	{"vertexColour", PortType::Colour},
	{"objectPosition", PortType::Vec3},
};
constexpr PortDeclaration kUniformParamOutputs[] = {
	{"value", PortType::Vec4},
	{"scalar", PortType::Float},
};
constexpr PortDeclaration kTextureInputOutputs[] = {
	{"texture", PortType::Texture2D},
	{"sampler", PortType::Sampler},
};

// --- Shared scalar math signatures ---
constexpr PortDeclaration kFloatUnaryInputs[] = {
	{"value", PortType::Float},
};
constexpr PortDeclaration kFloatBinaryInputs[] = {
	{"a", PortType::Float},
	{"b", PortType::Float},
};
constexpr PortDeclaration kFloatStepInputs[] = {
	{"edge", PortType::Float},
	{"value", PortType::Float},
};
constexpr PortDeclaration kFloatPowerInputs[] = {
	{"base", PortType::Float},
	{"exponent", PortType::Float},
};
constexpr PortDeclaration kFloatClampInputs[] = {
	{"value", PortType::Float},
	{"min", PortType::Float},
	{"max", PortType::Float},
};
constexpr PortDeclaration kFloatMixInputs[] = {
	{"a", PortType::Float},
	{"b", PortType::Float},
	{"factor", PortType::Float},
};
constexpr PortDeclaration kFloatSmoothstepInputs[] = {
	{"edge0", PortType::Float},
	{"edge1", PortType::Float},
	{"value", PortType::Float},
};
constexpr PortDeclaration kFloatOutputs[] = {
	{"result", PortType::Float},
};

// --- Vector & colour math signatures ---
constexpr PortDeclaration kVec4MixInputs[] = {
	{"a", PortType::Vec4},
	{"b", PortType::Vec4},
	{"factor", PortType::Float},
};
constexpr PortDeclaration kVec4ClampInputs[] = {
	{"value", PortType::Vec4},
	{"min", PortType::Float},
	{"max", PortType::Float},
};
constexpr PortDeclaration kVec3BinaryInputs[] = {
	{"a", PortType::Vec3},
	{"b", PortType::Vec3},
};
constexpr PortDeclaration kVec3ScaleInputs[] = {
	{"vector", PortType::Vec3},
	{"scale", PortType::Float},
};
constexpr PortDeclaration kVec3MixInputs[] = {
	{"a", PortType::Vec3},
	{"b", PortType::Vec3},
	{"factor", PortType::Float},
};
constexpr PortDeclaration kVec3UnaryInputs[] = {
	{"vector", PortType::Vec3},
};
constexpr PortDeclaration kVec3ReflectInputs[] = {
	{"incident", PortType::Vec3},
	{"normal", PortType::Vec3},
};
constexpr PortDeclaration kVec3ClampInputs[] = {
	{"value", PortType::Vec3},
	{"min", PortType::Vec3},
	{"max", PortType::Vec3},
};
constexpr PortDeclaration kVec3SmoothstepInputs[] = {
	{"edge0", PortType::Vec3},
	{"edge1", PortType::Vec3},
	{"x", PortType::Vec3},
};
constexpr PortDeclaration kVec3Outputs[] = {
	{"result", PortType::Vec3},
};
constexpr PortDeclaration kVec2Ports[] = {
	{"x", PortType::Float},
	{"y", PortType::Float},
};
constexpr PortDeclaration kVec2Out[] = {
	{"vector", PortType::Vec2},
};
constexpr PortDeclaration kVec3Ports[] = {
	{"x", PortType::Float},
	{"y", PortType::Float},
	{"z", PortType::Float},
};
constexpr PortDeclaration kVec3Out[] = {
	{"vector", PortType::Vec3},
};
constexpr PortDeclaration kVec4Ports[] = {
	{"x", PortType::Float},
	{"y", PortType::Float},
	{"z", PortType::Float},
	{"w", PortType::Float},
};
constexpr PortDeclaration kVec4Out[] = {
	{"vector", PortType::Vec4},
};
constexpr PortDeclaration kColourPorts[] = {
	{"r", PortType::Float},
	{"g", PortType::Float},
	{"b", PortType::Float},
	{"a", PortType::Float},
};
constexpr PortDeclaration kColourIn[] = {
	{"colour", PortType::Colour},
};
constexpr PortDeclaration kColourOut[] = {
	{"colour", PortType::Colour},
};
constexpr PortDeclaration kScalarValueOut[] = {
	{"value", PortType::Float},
};

// --- Surface & procedural signatures ---
constexpr PortDeclaration kNormalMapInputs[] = {
	{"sample", PortType::Vec3},
	{"normal", PortType::Vec3},
	{"tangent", PortType::Vec4},
	{"strength", PortType::Float},
};
constexpr PortDeclaration kNormalOut[] = {
	{"normal", PortType::Vec3},
};
constexpr PortDeclaration kUvTransformInputs[] = {
	{"uv", PortType::Vec2},
	{"scale", PortType::Vec2},
	{"offset", PortType::Vec2},
	{"rotation", PortType::Float},
};
constexpr PortDeclaration kUvOut[] = {
	{"uv", PortType::Vec2},
};
constexpr PortDeclaration kFresnelInputs[] = {
	{"normal", PortType::Vec3},
	{"viewDir", PortType::Vec3},
	{"ior", PortType::Float},
};
constexpr PortDeclaration kFactorOut[] = {
	{"factor", PortType::Float},
};
constexpr PortDeclaration kCheckerInputs[] = {
	{"uv", PortType::Vec2},
	{"scale", PortType::Float},
	{"colourA", PortType::Colour},
	{"colourB", PortType::Colour},
};
constexpr PortDeclaration kCheckerOutputs[] = {
	{"colour", PortType::Colour},
	{"factor", PortType::Float},
};
constexpr PortDeclaration kValueNoise2DInputs[] = {
	{"uv", PortType::Vec2},
	{"scale", PortType::Float},
};

// --- Vertex-stage signatures (`lambert.vert.hlsl` VsInput / VsOutput) ---
constexpr PortDeclaration kVertexInputOutputs[] = {
	{"position", PortType::Vec3},
	{"normal", PortType::Vec3},
	{"tangent", PortType::Vec4},
	{"colour", PortType::Colour},
	{"uv0", PortType::Vec2},
	{"uv1", PortType::Vec2},
	{"vertexIndex", PortType::Float},
};
constexpr PortDeclaration kVertexTransformOutputs[] = {
	{"viewProjection", PortType::Mat4},
	{"model", PortType::Mat4},
	{"tint", PortType::Colour},
};
constexpr PortDeclaration kMat4MulVec4Inputs[] = {
	{"matrix", PortType::Mat4},
	{"vector", PortType::Vec4},
};
constexpr PortDeclaration kMat4MulVec4Outputs[] = {
	{"result", PortType::Vec4},
};
constexpr PortDeclaration kMat4MulPointInputs[] = {
	{"matrix", PortType::Mat4},
	{"point", PortType::Vec3},
};
constexpr PortDeclaration kMat4MulDirectionInputs[] = {
	{"matrix", PortType::Mat4},
	{"direction", PortType::Vec3},
};
constexpr PortDeclaration kVertexOutputInputs[] = {
	{"clipPosition", PortType::Vec4},
	{"normal", PortType::Vec3},
	{"colour", PortType::Colour},
	{"worldPosition", PortType::Vec3},
	{"uv0", PortType::Vec2},
	{"tangent", PortType::Vec4},
	{"uv1", PortType::Vec2},
	{"objectPosition", PortType::Vec3},
};

// --- Branchless selection, derivatives, explicit-LOD & Lotte forward signatures ---
constexpr PortDeclaration kFloatSelectInputs[] = {
	{"condition", PortType::Float},
	{"trueValue", PortType::Float},
	{"falseValue", PortType::Float},
};
constexpr PortDeclaration kVec3SelectInputs[] = {
	{"condition", PortType::Float},
	{"trueValue", PortType::Vec3},
	{"falseValue", PortType::Vec3},
};
constexpr PortDeclaration kVec4SelectInputs[] = {
	{"condition", PortType::Float},
	{"trueValue", PortType::Vec4},
	{"falseValue", PortType::Vec4},
};
constexpr PortDeclaration kScreenPositionOutputs[] = {
	{"pixelCoord", PortType::Vec2},
	{"depth", PortType::Float},
};
constexpr PortDeclaration kVec2UnaryInputs[] = {
	{"value", PortType::Vec2},
};
constexpr PortDeclaration kVec2DerivOutputs[] = {
	{"result", PortType::Vec2},
};
constexpr PortDeclaration kVec3DerivInputs[] = {
	{"value", PortType::Vec3},
};
constexpr PortDeclaration kTextureSampleLodInputs[] = {
	{"texture", PortType::Texture2D},
	{"uv", PortType::Vec2},
	{"lod", PortType::Float},
};
constexpr PortDeclaration kFrameLightingOutputs[] = {
	{"lightDirection", PortType::Vec3},
	{"lightColour", PortType::Vec3},
	{"ambient", PortType::Vec3},
	{"ambientShadowStrength", PortType::Float},
	{"cameraPosition", PortType::Vec3},
	{"fogColour", PortType::Vec3},
	{"fogDensity", PortType::Float},
	{"lightViewProjection", PortType::Mat4},
	{"shadowParameters", PortType::Vec4},
	{"environmentParameters", PortType::Vec4},
	{"shadowCascadeSplits", PortType::Vec4},
	{"lightViewProjection1", PortType::Mat4},
	{"lightViewProjection2", PortType::Mat4},
	{"spotViewProjection", PortType::Mat4},
	{"spotShadowParameters", PortType::Vec4},
	{"shadowAtlas", PortType::Vec4},
};
constexpr PortDeclaration kForwardOutputInputs[] = {
	{"radiance", PortType::Vec3},
	{"opacity", PortType::Float},
	{"normal", PortType::Vec3},
	{"roughness", PortType::Float},
	{"ambient", PortType::Vec3},
	{"ambientSpecularShare", PortType::Float},
	{"ior", PortType::Float},
	{"alphaCutoff", PortType::Float},
};

// --- Cubemap / 2D-array IBL, read-only SSBOs, RepeatLoop and extra math signatures ---
constexpr PortDeclaration kTextureCubeInputOutputs[] = {
	{"texture", PortType::TextureCube},
	{"sampler", PortType::Sampler},
};
constexpr PortDeclaration kTexture2DArrayInputOutputs[] = {
	{"texture", PortType::Texture2DArray},
	{"sampler", PortType::Sampler},
};
constexpr PortDeclaration kSampleCubeLodInputs[] = {
	{"texture", PortType::TextureCube},
	{"direction", PortType::Vec3},
	{"lod", PortType::Float},
};
constexpr PortDeclaration kSampleTexture2DArrayLodInputs[] = {
	{"texture", PortType::Texture2DArray},
	{"uv", PortType::Vec2},
	{"layer", PortType::Float},
	{"lod", PortType::Float},
};
constexpr PortDeclaration kStorageBufferInputOutputs[] = {
	{"buffer", PortType::StorageBuffer},
};
constexpr PortDeclaration kStorageBufferLoadInputs[] = {
	{"buffer", PortType::StorageBuffer},
	{"index", PortType::Float},
};
constexpr PortDeclaration kFloatAtan2Inputs[] = {
	{"y", PortType::Float},
	{"x", PortType::Float},
};
constexpr PortDeclaration kVec3RefractInputs[] = {
	{"incident", PortType::Vec3},
	{"normal", PortType::Vec3},
	{"eta", PortType::Float},
};

constexpr NodeType kNodeTypes[] = {
	// `labelKey` values are localisation keys, not captions: the UI looks them up.
	{NodeKind::Output, "spirv_graph.node.output", kOutputInputs, {}},
	{NodeKind::Constant, "spirv_graph.node.constant", {}, kConstantOutputs},
	{NodeKind::Time, "spirv_graph.node.time", {}, kTimeOutputs},
	{NodeKind::Add, "spirv_graph.node.add", kAddInputs, kAddOutputs},
	{NodeKind::Multiply, "spirv_graph.node.multiply", kMultiplyInputs, kMultiplyOutputs},
	{NodeKind::TextureSample, "spirv_graph.node.texture_sample", kTextureSampleInputs,
			kTextureSampleOutputs},

	{NodeKind::SurfaceOutput, "spirv_graph.node.surface_output", kSurfaceOutputInputs, {}},

	{NodeKind::ConstantFloat, "spirv_graph.node.constant_float", {}, kConstantFloatOutputs},
	{NodeKind::ConstantVec2, "spirv_graph.node.constant_vec2", {}, kConstantVec2Outputs},
	{NodeKind::ConstantVec3, "spirv_graph.node.constant_vec3", {}, kConstantVec3Outputs},
	{NodeKind::TexCoord, "spirv_graph.node.tex_coord", {}, kTexCoordOutputs},
	{NodeKind::Geometry, "spirv_graph.node.geometry", {}, kGeometryOutputs},
	{NodeKind::UniformParam, "spirv_graph.node.uniform_param", {}, kUniformParamOutputs},
	{NodeKind::TextureInput, "spirv_graph.node.texture_input", {}, kTextureInputOutputs},

	{NodeKind::FloatAdd, "spirv_graph.node.float_add", kFloatBinaryInputs, kFloatOutputs},
	{NodeKind::FloatSubtract, "spirv_graph.node.float_subtract", kFloatBinaryInputs, kFloatOutputs},
	{NodeKind::FloatMultiply, "spirv_graph.node.float_multiply", kFloatBinaryInputs, kFloatOutputs},
	{NodeKind::FloatDivide, "spirv_graph.node.float_divide", kFloatBinaryInputs, kFloatOutputs},
	{NodeKind::FloatMin, "spirv_graph.node.float_min", kFloatBinaryInputs, kFloatOutputs},
	{NodeKind::FloatMax, "spirv_graph.node.float_max", kFloatBinaryInputs, kFloatOutputs},
	{NodeKind::FloatClamp, "spirv_graph.node.float_clamp", kFloatClampInputs, kFloatOutputs},
	{NodeKind::FloatMix, "spirv_graph.node.float_mix", kFloatMixInputs, kFloatOutputs},
	{NodeKind::FloatSmoothstep, "spirv_graph.node.float_smoothstep", kFloatSmoothstepInputs,
			kFloatOutputs},
	{NodeKind::FloatPower, "spirv_graph.node.float_power", kFloatPowerInputs, kFloatOutputs},
	{NodeKind::FloatSqrt, "spirv_graph.node.float_sqrt", kFloatUnaryInputs, kFloatOutputs},
	{NodeKind::FloatAbs, "spirv_graph.node.float_abs", kFloatUnaryInputs, kFloatOutputs},
	{NodeKind::FloatFloor, "spirv_graph.node.float_floor", kFloatUnaryInputs, kFloatOutputs},
	{NodeKind::FloatFract, "spirv_graph.node.float_fract", kFloatUnaryInputs, kFloatOutputs},
	{NodeKind::FloatSin, "spirv_graph.node.float_sin", kFloatUnaryInputs, kFloatOutputs},
	{NodeKind::FloatCos, "spirv_graph.node.float_cos", kFloatUnaryInputs, kFloatOutputs},
	{NodeKind::FloatStep, "spirv_graph.node.float_step", kFloatStepInputs, kFloatOutputs},
	{NodeKind::FloatNegate, "spirv_graph.node.float_negate", kFloatUnaryInputs, kFloatOutputs},
	{NodeKind::FloatOneMinus, "spirv_graph.node.float_one_minus", kFloatUnaryInputs, kFloatOutputs},

	{NodeKind::Subtract, "spirv_graph.node.subtract", kAddInputs, kAddOutputs},
	{NodeKind::Divide, "spirv_graph.node.divide", kAddInputs, kAddOutputs},
	{NodeKind::Mix, "spirv_graph.node.mix", kVec4MixInputs, kAddOutputs},
	{NodeKind::Clamp, "spirv_graph.node.clamp", kVec4ClampInputs, kAddOutputs},
	{NodeKind::Vec3Add, "spirv_graph.node.vec3_add", kVec3BinaryInputs, kVec3Outputs},
	{NodeKind::Vec3Subtract, "spirv_graph.node.vec3_subtract", kVec3BinaryInputs, kVec3Outputs},
	{NodeKind::Vec3Multiply, "spirv_graph.node.vec3_multiply", kVec3BinaryInputs, kVec3Outputs},
	{NodeKind::Vec3Scale, "spirv_graph.node.vec3_scale", kVec3ScaleInputs, kVec3Outputs},
	{NodeKind::Vec3Mix, "spirv_graph.node.vec3_mix", kVec3MixInputs, kVec3Outputs},
	{NodeKind::Vec3Dot, "spirv_graph.node.vec3_dot", kVec3BinaryInputs, kFloatOutputs},
	{NodeKind::Vec3Cross, "spirv_graph.node.vec3_cross", kVec3BinaryInputs, kVec3Outputs},
	{NodeKind::Vec3Normalize, "spirv_graph.node.vec3_normalize", kVec3UnaryInputs, kVec3Outputs},
	{NodeKind::Vec3Length, "spirv_graph.node.vec3_length", kVec3UnaryInputs, kFloatOutputs},
	{NodeKind::Vec3Reflect, "spirv_graph.node.vec3_reflect", kVec3ReflectInputs, kVec3Outputs},
	{NodeKind::CombineVec2, "spirv_graph.node.combine_vec2", kVec2Ports, kVec2Out},
	{NodeKind::SeparateVec2, "spirv_graph.node.separate_vec2", kVec2Out, kVec2Ports},
	{NodeKind::CombineVec3, "spirv_graph.node.combine_vec3", kVec3Ports, kVec3Out},
	{NodeKind::SeparateVec3, "spirv_graph.node.separate_vec3", kVec3Out, kVec3Ports},
	{NodeKind::CombineVec4, "spirv_graph.node.combine_vec4", kVec4Ports, kVec4Out},
	{NodeKind::SeparateVec4, "spirv_graph.node.separate_vec4", kVec4Out, kVec4Ports},
	{NodeKind::CombineColour, "spirv_graph.node.combine_colour", kColourPorts, kColourOut},
	{NodeKind::SeparateColour, "spirv_graph.node.separate_colour", kColourIn, kColourPorts},
	{NodeKind::SrgbToLinear, "spirv_graph.node.srgb_to_linear", kColourIn, kColourOut},
	{NodeKind::LinearToSrgb, "spirv_graph.node.linear_to_srgb", kColourIn, kColourOut},
	{NodeKind::Luminance, "spirv_graph.node.luminance", kColourIn, kScalarValueOut},

	{NodeKind::NormalMap, "spirv_graph.node.normal_map", kNormalMapInputs, kNormalOut},
	{NodeKind::UvTransform, "spirv_graph.node.uv_transform", kUvTransformInputs, kUvOut},
	{NodeKind::Fresnel, "spirv_graph.node.fresnel", kFresnelInputs, kFactorOut},
	{NodeKind::CheckerTexture, "spirv_graph.node.checker_texture", kCheckerInputs, kCheckerOutputs},
	{NodeKind::ValueNoise2D, "spirv_graph.node.value_noise_2d", kValueNoise2DInputs,
			kScalarValueOut},

	// Dynamic ports are resolved against the owning or referenced CompositeNodeDef.
	{NodeKind::GroupInput, "spirv_graph.node.group_input", {}, {}},
	{NodeKind::GroupOutput, "spirv_graph.node.group_output", {}, {}},
	{NodeKind::GroupInstance, "spirv_graph.node.group_instance", {}, {}},

	// Vertex-stage nodes (`Stage::Vertex`).
	{NodeKind::VertexInput, "spirv_graph.node.vertex_input", {}, kVertexInputOutputs},
	{NodeKind::VertexTransform, "spirv_graph.node.vertex_transform", {},
			kVertexTransformOutputs},
	{NodeKind::Mat4MulVec4, "spirv_graph.node.mat4_mul_vec4", kMat4MulVec4Inputs,
			kMat4MulVec4Outputs},
	{NodeKind::Mat4MulPoint, "spirv_graph.node.mat4_mul_point", kMat4MulPointInputs,
			kVec3Outputs},
	{NodeKind::Mat4MulDirection, "spirv_graph.node.mat4_mul_direction", kMat4MulDirectionInputs,
			kVec3Outputs},
	{NodeKind::VertexOutput, "spirv_graph.node.vertex_output", kVertexOutputInputs, {}},

	// Transcendental / fast math.
	{NodeKind::FloatExp, "spirv_graph.node.float_exp", kFloatUnaryInputs, kFloatOutputs},
	{NodeKind::FloatExp2, "spirv_graph.node.float_exp2", kFloatUnaryInputs, kFloatOutputs},
	{NodeKind::FloatLog, "spirv_graph.node.float_log", kFloatUnaryInputs, kFloatOutputs},
	{NodeKind::FloatRsqrt, "spirv_graph.node.float_rsqrt", kFloatUnaryInputs, kFloatOutputs},

	// Branchless SSA selection and comparison.
	{NodeKind::FloatLessThan, "spirv_graph.node.float_less_than", kFloatBinaryInputs,
			kFloatOutputs},
	{NodeKind::FloatSelect, "spirv_graph.node.float_select", kFloatSelectInputs, kFloatOutputs},
	{NodeKind::Vec3Select, "spirv_graph.node.vec3_select", kVec3SelectInputs, kVec3Outputs},
	{NodeKind::Vec4Select, "spirv_graph.node.vec4_select", kVec4SelectInputs, kAddOutputs},

	// Fragment hardware inputs and derivatives.
	{NodeKind::ScreenPosition, "spirv_graph.node.screen_position", {}, kScreenPositionOutputs},
	{NodeKind::DdxVec3, "spirv_graph.node.ddx_vec3", kVec3DerivInputs, kVec3Outputs},
	{NodeKind::DdyVec3, "spirv_graph.node.ddy_vec3", kVec3DerivInputs, kVec3Outputs},
	{NodeKind::DdxVec2, "spirv_graph.node.ddx_vec2", kVec2UnaryInputs, kVec2DerivOutputs},
	{NodeKind::DdyVec2, "spirv_graph.node.ddy_vec2", kVec2UnaryInputs, kVec2DerivOutputs},

	// Explicit-LOD texture sampling.
	{NodeKind::TextureSampleLod, "spirv_graph.node.texture_sample_lod", kTextureSampleLodInputs,
			kTextureSampleOutputs},

	// Lotte forward PBR contract.
	{NodeKind::FrameLighting, "spirv_graph.node.frame_lighting", {}, kFrameLightingOutputs},
	{NodeKind::ForwardOutput, "spirv_graph.node.forward_output", kForwardOutputInputs, {}},

	// Cubemap / 2D-array IBL sampling, read-only storage buffers, structured loops and extra math.
	{NodeKind::TextureCubeInput, "spirv_graph.node.texture_cube_input", {},
			kTextureCubeInputOutputs},
	{NodeKind::Texture2DArrayInput, "spirv_graph.node.texture_2d_array_input", {},
			kTexture2DArrayInputOutputs},
	{NodeKind::SampleCubeLod, "spirv_graph.node.sample_cube_lod", kSampleCubeLodInputs,
			kTextureSampleOutputs},
	{NodeKind::SampleTexture2DArrayLod, "spirv_graph.node.sample_texture_2d_array_lod",
			kSampleTexture2DArrayLodInputs, kTextureSampleOutputs},
	{NodeKind::StorageBufferInput, "spirv_graph.node.storage_buffer_input", {},
			kStorageBufferInputOutputs},
	{NodeKind::StorageBufferLoadVec4, "spirv_graph.node.storage_buffer_load_vec4",
			kStorageBufferLoadInputs, kVec4Out},
	{NodeKind::StorageBufferLoadUint, "spirv_graph.node.storage_buffer_load_uint",
			kStorageBufferLoadInputs, kFloatOutputs},
	// Dynamic ports are resolved against the loop body CompositeNodeDef.
	{NodeKind::RepeatLoop, "spirv_graph.node.repeat_loop", {}, {}},
	{NodeKind::FloatMod, "spirv_graph.node.float_mod", kFloatBinaryInputs, kFloatOutputs},
	{NodeKind::FloatAtan2, "spirv_graph.node.float_atan2", kFloatAtan2Inputs, kFloatOutputs},
	{NodeKind::Vec3Refract, "spirv_graph.node.vec3_refract", kVec3RefractInputs, kVec3Outputs},
	{NodeKind::DdxFloat, "spirv_graph.node.ddx_float", kFloatUnaryInputs, kFloatOutputs},
	{NodeKind::DdyFloat, "spirv_graph.node.ddy_float", kFloatUnaryInputs, kFloatOutputs},
	{NodeKind::FloatAcos, "spirv_graph.node.float_acos", kFloatUnaryInputs, kFloatOutputs},
	{NodeKind::FloatTan, "spirv_graph.node.float_tan", kFloatUnaryInputs, kFloatOutputs},
	{NodeKind::FloatAsin, "spirv_graph.node.float_asin", kFloatUnaryInputs, kFloatOutputs},
	{NodeKind::FloatAtan, "spirv_graph.node.float_atan", kFloatUnaryInputs, kFloatOutputs},
	{NodeKind::FloatCeil, "spirv_graph.node.float_ceil", kFloatUnaryInputs, kFloatOutputs},
	{NodeKind::FloatRound, "spirv_graph.node.float_round", kFloatUnaryInputs, kFloatOutputs},
	{NodeKind::FloatSign, "spirv_graph.node.float_sign", kFloatUnaryInputs, kFloatOutputs},
	{NodeKind::Vec3Distance, "spirv_graph.node.vec3_distance", kVec3BinaryInputs, kFloatOutputs},
	{NodeKind::Vec3Project, "spirv_graph.node.vec3_project", kVec3BinaryInputs, kVec3Outputs},
	{NodeKind::Vec3Floor, "spirv_graph.node.vec3_floor", kVec3UnaryInputs, kVec3Outputs},
	{NodeKind::Vec3Fract, "spirv_graph.node.vec3_fract", kVec3UnaryInputs, kVec3Outputs},
	{NodeKind::Vec3Abs, "spirv_graph.node.vec3_abs", kVec3UnaryInputs, kVec3Outputs},
	{NodeKind::Vec3Min, "spirv_graph.node.vec3_min", kVec3BinaryInputs, kVec3Outputs},
	{NodeKind::Vec3Max, "spirv_graph.node.vec3_max", kVec3BinaryInputs, kVec3Outputs},
	{NodeKind::Vec3Clamp, "spirv_graph.node.vec3_clamp", kVec3ClampInputs, kVec3Outputs},
	{NodeKind::Vec3Smoothstep, "spirv_graph.node.vec3_smoothstep", kVec3SmoothstepInputs,
			kVec3Outputs},
};

/** @brief One row of a kind/name table. */
struct KindName {
	NodeKind kind;
	const char* name;
};

/** @brief One row of a type/name table. */
struct TypeName {
	PortType type;
	const char* name;
};

constexpr KindName kKindNames[] = {
	{NodeKind::Output, "Output"},
	{NodeKind::Constant, "Constant"},
	{NodeKind::Time, "Time"},
	{NodeKind::Add, "Add"},
	{NodeKind::Multiply, "Multiply"},
	{NodeKind::TextureSample, "TextureSample"},
	{NodeKind::SurfaceOutput, "SurfaceOutput"},
	{NodeKind::ConstantFloat, "ConstantFloat"},
	{NodeKind::ConstantVec2, "ConstantVec2"},
	{NodeKind::ConstantVec3, "ConstantVec3"},
	{NodeKind::TexCoord, "TexCoord"},
	{NodeKind::Geometry, "Geometry"},
	{NodeKind::UniformParam, "UniformParam"},
	{NodeKind::TextureInput, "TextureInput"},
	{NodeKind::FloatAdd, "FloatAdd"},
	{NodeKind::FloatSubtract, "FloatSubtract"},
	{NodeKind::FloatMultiply, "FloatMultiply"},
	{NodeKind::FloatDivide, "FloatDivide"},
	{NodeKind::FloatMin, "FloatMin"},
	{NodeKind::FloatMax, "FloatMax"},
	{NodeKind::FloatClamp, "FloatClamp"},
	{NodeKind::FloatMix, "FloatMix"},
	{NodeKind::FloatSmoothstep, "FloatSmoothstep"},
	{NodeKind::FloatPower, "FloatPower"},
	{NodeKind::FloatSqrt, "FloatSqrt"},
	{NodeKind::FloatAbs, "FloatAbs"},
	{NodeKind::FloatFloor, "FloatFloor"},
	{NodeKind::FloatFract, "FloatFract"},
	{NodeKind::FloatSin, "FloatSin"},
	{NodeKind::FloatCos, "FloatCos"},
	{NodeKind::FloatStep, "FloatStep"},
	{NodeKind::FloatNegate, "FloatNegate"},
	{NodeKind::FloatOneMinus, "FloatOneMinus"},
	{NodeKind::Subtract, "Subtract"},
	{NodeKind::Divide, "Divide"},
	{NodeKind::Mix, "Mix"},
	{NodeKind::Clamp, "Clamp"},
	{NodeKind::Vec3Add, "Vec3Add"},
	{NodeKind::Vec3Subtract, "Vec3Subtract"},
	{NodeKind::Vec3Multiply, "Vec3Multiply"},
	{NodeKind::Vec3Scale, "Vec3Scale"},
	{NodeKind::Vec3Mix, "Vec3Mix"},
	{NodeKind::Vec3Dot, "Vec3Dot"},
	{NodeKind::Vec3Cross, "Vec3Cross"},
	{NodeKind::Vec3Normalize, "Vec3Normalize"},
	{NodeKind::Vec3Length, "Vec3Length"},
	{NodeKind::Vec3Reflect, "Vec3Reflect"},
	{NodeKind::CombineVec2, "CombineVec2"},
	{NodeKind::SeparateVec2, "SeparateVec2"},
	{NodeKind::CombineVec3, "CombineVec3"},
	{NodeKind::SeparateVec3, "SeparateVec3"},
	{NodeKind::CombineVec4, "CombineVec4"},
	{NodeKind::SeparateVec4, "SeparateVec4"},
	{NodeKind::CombineColour, "CombineColour"},
	{NodeKind::SeparateColour, "SeparateColour"},
	{NodeKind::SrgbToLinear, "SrgbToLinear"},
	{NodeKind::LinearToSrgb, "LinearToSrgb"},
	{NodeKind::Luminance, "Luminance"},
	{NodeKind::NormalMap, "NormalMap"},
	{NodeKind::UvTransform, "UvTransform"},
	{NodeKind::Fresnel, "Fresnel"},
	{NodeKind::CheckerTexture, "CheckerTexture"},
	{NodeKind::ValueNoise2D, "ValueNoise2D"},
	{NodeKind::GroupInput, "GroupInput"},
	{NodeKind::GroupOutput, "GroupOutput"},
	{NodeKind::GroupInstance, "GroupInstance"},
	{NodeKind::VertexInput, "VertexInput"},
	{NodeKind::VertexTransform, "VertexTransform"},
	{NodeKind::Mat4MulVec4, "Mat4MulVec4"},
	{NodeKind::Mat4MulPoint, "Mat4MulPoint"},
	{NodeKind::Mat4MulDirection, "Mat4MulDirection"},
	{NodeKind::VertexOutput, "VertexOutput"},
	{NodeKind::FloatExp, "FloatExp"},
	{NodeKind::FloatExp2, "FloatExp2"},
	{NodeKind::FloatLog, "FloatLog"},
	{NodeKind::FloatRsqrt, "FloatRsqrt"},
	{NodeKind::FloatLessThan, "FloatLessThan"},
	{NodeKind::FloatSelect, "FloatSelect"},
	{NodeKind::Vec3Select, "Vec3Select"},
	{NodeKind::Vec4Select, "Vec4Select"},
	{NodeKind::ScreenPosition, "ScreenPosition"},
	{NodeKind::DdxVec3, "DdxVec3"},
	{NodeKind::DdyVec3, "DdyVec3"},
	{NodeKind::DdxVec2, "DdxVec2"},
	{NodeKind::DdyVec2, "DdyVec2"},
	{NodeKind::TextureSampleLod, "TextureSampleLod"},
	{NodeKind::FrameLighting, "FrameLighting"},
	{NodeKind::ForwardOutput, "ForwardOutput"},
	{NodeKind::TextureCubeInput, "TextureCubeInput"},
	{NodeKind::Texture2DArrayInput, "Texture2DArrayInput"},
	{NodeKind::SampleCubeLod, "SampleCubeLod"},
	{NodeKind::SampleTexture2DArrayLod, "SampleTexture2DArrayLod"},
	{NodeKind::StorageBufferInput, "StorageBufferInput"},
	{NodeKind::StorageBufferLoadVec4, "StorageBufferLoadVec4"},
	{NodeKind::StorageBufferLoadUint, "StorageBufferLoadUint"},
	{NodeKind::RepeatLoop, "RepeatLoop"},
	{NodeKind::FloatMod, "FloatMod"},
	{NodeKind::FloatAtan2, "FloatAtan2"},
	{NodeKind::Vec3Refract, "Vec3Refract"},
	{NodeKind::DdxFloat, "DdxFloat"},
	{NodeKind::DdyFloat, "DdyFloat"},
	{NodeKind::FloatAcos, "FloatAcos"},
	{NodeKind::FloatTan, "FloatTan"},
	{NodeKind::FloatAsin, "FloatAsin"},
	{NodeKind::FloatAtan, "FloatAtan"},
	{NodeKind::FloatCeil, "FloatCeil"},
	{NodeKind::FloatRound, "FloatRound"},
	{NodeKind::FloatSign, "FloatSign"},
	{NodeKind::Vec3Distance, "Vec3Distance"},
	{NodeKind::Vec3Project, "Vec3Project"},
	{NodeKind::Vec3Floor, "Vec3Floor"},
	{NodeKind::Vec3Fract, "Vec3Fract"},
	{NodeKind::Vec3Abs, "Vec3Abs"},
	{NodeKind::Vec3Min, "Vec3Min"},
	{NodeKind::Vec3Max, "Vec3Max"},
	{NodeKind::Vec3Clamp, "Vec3Clamp"},
	{NodeKind::Vec3Smoothstep, "Vec3Smoothstep"},
};

constexpr TypeName kTypeNames[] = {
	{PortType::Float, "Float"},
	{PortType::Vec2, "Vec2"},
	{PortType::Vec3, "Vec3"},
	{PortType::Vec4, "Vec4"},
	{PortType::Colour, "Colour"},
	{PortType::Mat4, "Mat4"},
	{PortType::Texture2D, "Texture2D"},
	{PortType::Sampler, "Sampler"},
	{PortType::TextureCube, "TextureCube"},
	{PortType::Texture2DArray, "Texture2DArray"},
	{PortType::StorageBuffer, "StorageBuffer"},
};

/** @brief One row of an issue/name table. */
struct IssueName {
	GraphIssue issue;
	const char* name;
};

constexpr IssueName kIssueNames[] = {
	{GraphIssue::DuplicateNodeId, "DuplicateNodeId"},
	{GraphIssue::UnknownNode, "UnknownNode"},
	{GraphIssue::PortOutOfRange, "PortOutOfRange"},
	{GraphIssue::TypeMismatch, "TypeMismatch"},
	{GraphIssue::CycleDetected, "CycleDetected"},
	{GraphIssue::UnknownGroup, "UnknownGroup"},
	{GraphIssue::GroupCycle, "GroupCycle"},
	{GraphIssue::DuplicateGroupName, "DuplicateGroupName"},
};

/** @brief Finds a node by id inside a node list, or nullptr. */
const Node* findNode(const std::vector<Node>& nodes, std::uint32_t id)
{
	const auto it = std::find_if(nodes.begin(), nodes.end(),
			[id](const Node& node) { return node.id == id; });
	return it == nodes.end() ? nullptr : &*it;
}

/**
 * @brief Whether a value of one port type may feed the other.
 *
 * `Colour` is a `Vec4` with intent: the distinction exists for the editor (a
 * colour picker, not four number boxes), not for the type system, so the two are
 * interchangeable in either direction. Everything else must match exactly - least
 * of all `Float` and `Vec4`, whose coercion would change the meaning of a graph.
 */
bool compatible(PortType from, PortType to)
{
	if (from == to) {
		return true;
	}
	const auto fourComponents = [](PortType type) {
		return type == PortType::Colour || type == PortType::Vec4;
	};
	return fourComponents(from) && fourComponents(to);
}

/** @brief The type of one port, resolving dynamic group ports when applicable. */
std::optional<PortType> portTypeOf(const Graph& root, const CompositeNodeDef* activeGroup,
		const Node& node, bool output, std::uint8_t index)
{
	if (node.kind == NodeKind::GroupInput) {
		if (!output || activeGroup == nullptr || index >= activeGroup->inputs.size()) {
			return std::nullopt;
		}
		return activeGroup->inputs[index].type;
	}
	if (node.kind == NodeKind::GroupOutput) {
		if (output || activeGroup == nullptr || index >= activeGroup->outputs.size()) {
			return std::nullopt;
		}
		return activeGroup->outputs[index].type;
	}
	if (node.kind == NodeKind::GroupInstance) {
		const CompositeNodeDef* target = findGroup(root, node.groupName);
		if (target == nullptr) {
			return std::nullopt;
		}
		const std::vector<DynamicPort>& ports = output ? target->outputs : target->inputs;
		if (index >= ports.size()) {
			return std::nullopt;
		}
		return ports[index].type;
	}
	if (node.kind == NodeKind::RepeatLoop) {
		const CompositeNodeDef* target = findGroup(root, node.groupName);
		if (target == nullptr) {
			return std::nullopt;
		}
		if (output) {
			return index == 0 ? std::optional<PortType>(PortType::Vec4) : std::nullopt;
		}
		if (index >= target->inputs.size()) {
			return std::nullopt;
		}
		return target->inputs[index].type;
	}

	const NodeType* type = nodeType(node.kind);
	if (type == nullptr) {
		return std::nullopt;
	}
	const std::span<const PortDeclaration> ports = output ? type->outputs : type->inputs;
	if (index >= ports.size()) {
		return std::nullopt;
	}
	return ports[index].type;
}

/** @brief Checks duplicate ids, group refs, link endpoints, port types and cycles in one scope. */
void validateScope(const Graph& root, const CompositeNodeDef* activeGroup,
		const std::vector<Node>& nodes, const std::vector<Link>& links,
		std::vector<GraphProblem>& problems)
{
	// 1. Ids must be unique within the scope.
	for (std::size_t i = 0; i < nodes.size(); ++i) {
		for (std::size_t j = i + 1; j < nodes.size(); ++j) {
			if (nodes[i].id == nodes[j].id) {
				problems.push_back({GraphIssue::DuplicateNodeId, nodes[i].id, kNoLink});
			}
		}
		if (nodes[i].kind == NodeKind::GroupInstance &&
				findGroup(root, nodes[i].groupName) == nullptr) {
			problems.push_back({GraphIssue::UnknownGroup, nodes[i].id, kNoLink});
		}
		if (nodes[i].kind == NodeKind::RepeatLoop) {
			const CompositeNodeDef* body = findGroup(root, nodes[i].groupName);
			if (body == nullptr) {
				problems.push_back({GraphIssue::UnknownGroup, nodes[i].id, kNoLink});
			} else if (body->inputs.size() < 2 || body->inputs[0].type != PortType::Float ||
					!compatible(body->inputs[1].type, PortType::Vec4) || body->outputs.empty() ||
					!compatible(body->outputs[0].type, PortType::Vec4)) {
				problems.push_back({GraphIssue::TypeMismatch, nodes[i].id, kNoLink});
			}
		}
	}

	// 2. Every link must name two existing nodes with valid, compatible ports.
	std::unordered_map<std::uint32_t, std::vector<std::size_t>> outgoing;
	for (std::size_t index = 0; index < links.size(); ++index) {
		const Link& link = links[index];
		const Node* from = findNode(nodes, link.fromNode);
		const Node* to = findNode(nodes, link.toNode);
		if (from == nullptr || to == nullptr) {
			problems.push_back({GraphIssue::UnknownNode,
					from == nullptr ? link.fromNode : link.toNode,
					static_cast<std::uint32_t>(index)});
			continue;
		}
		outgoing[from->id].push_back(index);

		// Avoid cascading PortOutOfRange when UnknownGroup was already emitted.
		const bool fromBadGroup = (from->kind == NodeKind::GroupInstance ||
				from->kind == NodeKind::RepeatLoop) &&
				findGroup(root, from->groupName) == nullptr;
		const bool toBadGroup = (to->kind == NodeKind::GroupInstance ||
				to->kind == NodeKind::RepeatLoop) &&
				findGroup(root, to->groupName) == nullptr;
		if (fromBadGroup || toBadGroup) {
			continue;
		}

		const std::optional<PortType> source =
				portTypeOf(root, activeGroup, *from, true, link.fromPort);
		const std::optional<PortType> target =
				portTypeOf(root, activeGroup, *to, false, link.toPort);
		if (!source.has_value() || !target.has_value()) {
			problems.push_back({GraphIssue::PortOutOfRange, to->id,
					static_cast<std::uint32_t>(index)});
			continue;
		}
		if (!compatible(*source, *target)) {
			problems.push_back({GraphIssue::TypeMismatch, to->id,
					static_cast<std::uint32_t>(index)});
		}
	}

	// 3. Reject directed cycles among links inside this scope (0=unvisited, 1=visiting, 2=done).
	std::unordered_map<std::uint32_t, int> colour;
	const auto dfs = [&](const auto& self, std::uint32_t nodeId) -> void {
		colour[nodeId] = 1;
		const auto it = outgoing.find(nodeId);
		if (it != outgoing.end()) {
			for (const std::size_t linkIdx : it->second) {
				const std::uint32_t next = links[linkIdx].toNode;
				const int state = colour[next];
				if (state == 1) {
					problems.push_back({GraphIssue::CycleDetected, next,
							static_cast<std::uint32_t>(linkIdx)});
				} else if (state == 0) {
					self(self, next);
				}
			}
		}
		colour[nodeId] = 2;
	};
	for (const Node& node : nodes) {
		if (colour[node.id] == 0) {
			dfs(dfs, node.id);
		}
	}
}

/** @brief Detects recursive cycles among composite group definitions. */
void validateGroupCycles(const Graph& root, std::vector<GraphProblem>& problems)
{
	std::unordered_map<std::string_view, int> colour;
	const auto dfs = [&](const auto& self, const CompositeNodeDef& group) -> void {
		colour[group.name] = 1;
		for (const Node& node : group.nodes) {
			if (node.kind != NodeKind::GroupInstance && node.kind != NodeKind::RepeatLoop) {
				continue;
			}
			const CompositeNodeDef* callee = findGroup(root, node.groupName);
			if (callee == nullptr) {
				continue;
			}
			const int state = colour[callee->name];
			if (state == 1) {
				problems.push_back({GraphIssue::GroupCycle, node.id, kNoLink});
			} else if (state == 0) {
				self(self, *callee);
			}
		}
		colour[group.name] = 2;
	};
	for (const CompositeNodeDef& group : root.groups) {
		if (colour[group.name] == 0) {
			dfs(dfs, group);
		}
	}
}

}

std::span<const NodeType> nodeTypes()
{
	return kNodeTypes;
}

const NodeType* nodeType(NodeKind kind)
{
	const auto it = std::find_if(std::begin(kNodeTypes), std::end(kNodeTypes),
			[kind](const NodeType& type) { return type.kind == kind; });
	return it == std::end(kNodeTypes) ? nullptr : &*it;
}

const char* nodeKindName(NodeKind kind)
{
	const auto it = std::find_if(std::begin(kKindNames), std::end(kKindNames),
			[kind](const KindName& row) { return row.kind == kind; });
	return it == std::end(kKindNames) ? "Unknown" : it->name;
}

std::optional<NodeKind> parseNodeKind(std::string_view name)
{
	const auto it = std::find_if(std::begin(kKindNames), std::end(kKindNames),
			[name](const KindName& row) { return name == row.name; });
	if (it == std::end(kKindNames)) {
		return std::nullopt;
	}
	return it->kind;
}

const char* portTypeName(PortType type)
{
	const auto it = std::find_if(std::begin(kTypeNames), std::end(kTypeNames),
			[type](const TypeName& row) { return row.type == type; });
	return it == std::end(kTypeNames) ? "Unknown" : it->name;
}

std::optional<PortType> parsePortType(std::string_view name)
{
	const auto it = std::find_if(std::begin(kTypeNames), std::end(kTypeNames),
			[name](const TypeName& row) { return name == row.name; });
	if (it == std::end(kTypeNames)) {
		return std::nullopt;
	}
	return it->type;
}

const char* graphIssueName(GraphIssue issue)
{
	const auto it = std::find_if(std::begin(kIssueNames), std::end(kIssueNames),
			[issue](const IssueName& row) { return row.issue == issue; });
	return it == std::end(kIssueNames) ? "Unknown" : it->name;
}

const CompositeNodeDef* findGroup(const Graph& graph, std::string_view name)
{
	const auto it = std::find_if(graph.groups.begin(), graph.groups.end(),
			[name](const CompositeNodeDef& group) { return group.name == name; });
	return it == graph.groups.end() ? nullptr : &*it;
}

std::vector<GraphProblem> validateGraph(const Graph& graph)
{
	std::vector<GraphProblem> problems;

	// Group names must be unique before resolving GroupInstance calls.
	for (std::size_t i = 0; i < graph.groups.size(); ++i) {
		for (std::size_t j = i + 1; j < graph.groups.size(); ++j) {
			if (graph.groups[i].name == graph.groups[j].name) {
				problems.push_back({GraphIssue::DuplicateGroupName, 0, kNoLink});
			}
		}
	}

	validateGroupCycles(graph, problems);
	for (const CompositeNodeDef& group : graph.groups) {
		validateScope(graph, &group, group.nodes, group.links, problems);
	}
	validateScope(graph, nullptr, graph.nodes, graph.links, problems);
	return problems;
}

}
