#ifndef SPIRV_GRAPH_GRAPH_HPP
#define SPIRV_GRAPH_GRAPH_HPP
/**
 * @file Graph.hpp
 * @brief The node-graph data model: ports, nodes, composite groups, links and the graph.
 *
 * Milestone (v) of `docs/graphics/SPIRV_ASM.md`: a procedural material node graph
 * with user-supplied composite node groups (`CompositeNodeDef` + `GroupInput` /
 * `GroupOutput` / `GroupInstance`). `CodeGen.hpp` flattens composite groups,
 * prunes unreachable nodes, allocates tight descriptor bindings for only the live
 * resources, and emits valid Vulkan 1.0 SPIR-V.
 *
 * Design boundaries preserved here:
 *
 *  - **Pure data-flow DAG with structured loops.** General arbitrary branches are
 *    not graph nodes; the only structured control flow the generator emits is an
 *    optional `alphaCutoff` `OpKill` inside `SurfaceOutput`/`ForwardOutput` and
 *    counted `RepeatLoop` nodes executing an acyclic `CompositeNodeDef` body.
 *  - **No mutable variables.** Every node is a pure function of its inputs; the
 *    only per-frame state is `Time` and host-supplied `UniformParam` / `TextureInput` /
 *    `TextureCubeInput` / `Texture2DArrayInput` / `StorageBufferInput`.
 *  - **No hard-coded descriptor slots.** A `TextureInput` carries a logical
 *    parameter index; the generator assigns tight sequential bindings only to
 *    resources actually reachable from the sink.
 *  - **No localisation.** `NodeType::labelKey` is a *key* the UI looks up; a caption
 *    never lives in C++ (`docs/PROCEDURAL.md` §1).
 */
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Spirv::Graph {

/** @brief The shader stage a graph is meant to become. */
enum class Stage : std::uint8_t {
	Fragment, ///< Writes colour attachments - the only stage the sink kinds model today.
	Vertex,   ///< Would write a clip-space position - not modelled yet (see `CodeGen.hpp`).
};

/** @brief What travels along a link, in the vocabulary of a shader author. */
enum class PortType : std::uint8_t {
	Float,     ///< One scalar component.
	Vec2,      ///< Two components - a UV, a 2D offset.
	Vec3,      ///< Three components - a normal, position or RGB vector.
	Vec4,      ///< Four components - a colour, a tangent or homogeneous vector.
	Colour,    ///< Four components with intent - interchangeable with `Vec4` (`NodeRegistry.cpp`).
	Mat4,           ///< A 4x4 matrix - a transform.
	Texture2D,      ///< A sampled 2D texture (the image, paired with a sampler at codegen).
	Sampler,        ///< A sampler state.
	TextureCube,    ///< A sampled cubemap texture (paired with a sampler at codegen).
	Texture2DArray, ///< A sampled 2D texture array (paired with a sampler at codegen).
	StorageBuffer,  ///< A read-only storage buffer (`vec4[]` or `uint[]`).
};

/** @brief The node kinds the registry knows; new kinds are a registry row. */
enum class NodeKind : std::uint8_t {
	// Original milestone (iv) kinds (kept in declaration order).
	Output,        ///< Single-target fragment sink (`SV_Target0`).
	Constant,      ///< A literal `vec4`, held in `Node::parameters` (`[x, y, z, w]`).
	Time,          ///< Seconds since start-up, supplied by the host per frame.
	Add,           ///< Component-wise addition of two `vec4`s.
	Multiply,      ///< Component-wise multiplication of two `vec4`s.
	TextureSample, ///< Fetch `texture` at `uv`.

	// Milestone (v) sink.
	SurfaceOutput, ///< Lotte 4-MRT PBR G-buffer sink matching `gbuffer.frag.hlsl`.

	// Inputs, constants, parameters and resources.
	ConstantFloat, ///< A literal `float` (`[x]`).
	ConstantVec2,  ///< A literal `vec2` (`[x, y]`).
	ConstantVec3,  ///< A literal `vec3` (`[x, y, z]`).
	TexCoord,      ///< Mesh UV channels (`uv0`, `uv1`).
	Geometry,      ///< Fragment interpolants (`position`, `normal`, `tangent`, `vertexColour`, `objectPosition`).
	UniformParam,  ///< Host material uniform parameter (`[paramIndex, default0..3]`).
	TextureInput,  ///< Host texture parameter (`[paramIndex]`), exposing `texture` and `sampler`.

	// Scalar math.
	FloatAdd,        ///< `a + b`.
	FloatSubtract,   ///< `a - b`.
	FloatMultiply,   ///< `a * b`.
	FloatDivide,     ///< `a / b`.
	FloatMin,        ///< `min(a, b)`.
	FloatMax,        ///< `max(a, b)`.
	FloatClamp,      ///< `clamp(value, min, max)`.
	FloatMix,        ///< `mix(a, b, factor)`.
	FloatSmoothstep, ///< `smoothstep(edge0, edge1, value)`.
	FloatPower,      ///< `pow(max(base, 0), exponent)`.
	FloatSqrt,       ///< `sqrt(max(value, 0))`.
	FloatAbs,        ///< `abs(value)`.
	FloatFloor,      ///< `floor(value)`.
	FloatFract,      ///< `fract(value)`.
	FloatSin,        ///< `sin(value)`.
	FloatCos,        ///< `cos(value)`.
	FloatStep,       ///< `step(edge, value)`.
	FloatNegate,     ///< `-value`.
	FloatOneMinus,   ///< `1 - value`.

	// Vector and colour math.
	Subtract,       ///< Component-wise `a - b` (`vec4`).
	Divide,         ///< Component-wise `a / b` (`vec4`).
	Mix,            ///< `mix(a, b, factor)` (`vec4`, scalar `factor`).
	Clamp,          ///< `clamp(value, min, max)` (`vec4`, scalar bounds).
	Vec3Add,        ///< Component-wise `a + b` (`vec3`).
	Vec3Subtract,   ///< Component-wise `a - b` (`vec3`).
	Vec3Multiply,   ///< Component-wise `a * b` (`vec3`).
	Vec3Scale,      ///< `vector * scale` (`vec3`).
	Vec3Mix,        ///< `mix(a, b, factor)` (`vec3`, scalar `factor`).
	Vec3Dot,        ///< `dot(a, b)`.
	Vec3Cross,      ///< `cross(a, b)`.
	Vec3Normalize,  ///< `normalize(vector)`.
	Vec3Length,     ///< `length(vector)`.
	Vec3Reflect,    ///< `reflect(incident, normal)`.
	CombineVec2,    ///< Pack `(x, y)` into `vec2`.
	SeparateVec2,   ///< Unpack `vec2` into `(x, y)`.
	CombineVec3,    ///< Pack `(x, y, z)` into `vec3`.
	SeparateVec3,   ///< Unpack `vec3` into `(x, y, z)`.
	CombineVec4,    ///< Pack `(x, y, z, w)` into `vec4`.
	SeparateVec4,   ///< Unpack `vec4` into `(x, y, z, w)`.
	CombineColour,  ///< Pack `(r, g, b, a)` into `Colour`.
	SeparateColour, ///< Unpack `Colour` into `(r, g, b, a)`.
	SrgbToLinear,   ///< Exact sRGB-to-linear transfer on RGB, preserving A.
	LinearToSrgb,   ///< Exact linear-to-sRGB transfer on RGB, preserving A.
	Luminance,      ///< Rec. 709 luminance `dot(rgb, (0.2126, 0.7152, 0.0722))`.

	// Surface and procedural helpers.
	NormalMap,      ///< Tangent-space normal unpacking and TBN transform.
	UvTransform,    ///< Scale, rotate (radians) and offset a `vec2` UV.
	Fresnel,        ///< Schlick Fresnel approximation from `normal`, `viewDir`, `ior`.
	CheckerTexture, ///< Procedural 2D checkerboard (`colour`, `factor`).
	ValueNoise2D,   ///< Procedural 2D value noise in `[0, 1]`.

	// Composite node groups (nestable, expanded by `flattenGraph()`).
	GroupInput,    ///< Entry node inside a `CompositeNodeDef`; dynamic outputs match `inputs`.
	GroupOutput,   ///< Exit node inside a `CompositeNodeDef`; dynamic inputs match `outputs`.
	GroupInstance, ///< Calls a `CompositeNodeDef` named by `Node::groupName`.

	// Vertex-stage nodes (`Stage::Vertex`).
	VertexInput,      ///< Vertex attributes matching `lambert.vert.hlsl` `VsInput` plus `vertexIndex`.
	VertexTransform,  ///< Lotte `b0`/`b4` transform uniforms (`viewProjection`, `model`, `tint`).
	Mat4MulVec4,      ///< `matrix * vector` (`vec4`).
	Mat4MulPoint,     ///< `(matrix * vec4(point, 1.0)).xyz`.
	Mat4MulDirection, ///< `(matrix * vec4(direction, 0.0)).xyz`.
	VertexOutput,     ///< Vertex stage sink (`clipPosition` plus `VsOutput` locations `0..6`).

	// Transcendental / fast math.
	FloatExp,   ///< `exp(value)`.
	FloatExp2,  ///< `exp2(value)`.
	FloatLog,   ///< `log(max(value, 1e-6))`.
	FloatRsqrt, ///< `inversesqrt(max(value, 1e-12))`.

	// Branchless SSA selection and comparison.
	FloatLessThan, ///< `a < b ? 1.0 : 0.0`.
	FloatSelect,   ///< `condition > 0.5 ? trueValue : falseValue` (`float`).
	Vec3Select,    ///< `condition > 0.5 ? trueValue : falseValue` (`vec3`).
	Vec4Select,    ///< `condition > 0.5 ? trueValue : falseValue` (`vec4`).

	// Fragment hardware inputs and screen-space derivatives.
	ScreenPosition, ///< Fragment `gl_FragCoord` (`pixelCoord: vec2, depth: float`).
	DdxVec3,        ///< Screen-space X derivative `dFdx(value)` (`vec3`, fragment-only).
	DdyVec3,        ///< Screen-space Y derivative `dFdy(value)` (`vec3`, fragment-only).
	DdxVec2,        ///< Screen-space X derivative `dFdx(value)` (`vec2`, fragment-only).
	DdyVec2,        ///< Screen-space Y derivative `dFdy(value)` (`vec2`, fragment-only).

	// Explicit-LOD texture fetch (valid in both Fragment and Vertex stages).
	TextureSampleLod, ///< Fetch `texture` at `uv` with explicit mip `lod`.

	// Lotte forward PBR contract (`frame_constants.hlsl` b0 + `lambert_core.frag.hlsl` 5-MRT).
	FrameLighting, ///< Reads Lotte `FrameUniforms` (`b0`) lighting, fog and shadow fields.
	ForwardOutput, ///< Lotte 5-MRT forward fragment sink matching `lambert_core.frag.hlsl`.

	// Cubemap / 2D-array IBL sampling, read-only storage buffers, structured loops and extra math.
	TextureCubeInput,        ///< Host cubemap parameter (`[paramIndex]`), exposing `(texture, sampler)`.
	Texture2DArrayInput,     ///< Host 2D-array texture parameter (`[paramIndex]`), exposing `(texture, sampler)`.
	SampleCubeLod,           ///< Fetch `TextureCube` along `direction` at explicit mip `lod`.
	SampleTexture2DArrayLod, ///< Fetch `Texture2DArray` at `(uv, layer)` and explicit mip `lod`.
	StorageBufferInput,      ///< Host read-only SSBO (`[paramIndex, elementKind]`: 0=`vec4[]`, 1=`uint[]`).
	StorageBufferLoadVec4,   ///< Load `vec4` element at `uint(max(index, 0))` from a `vec4[]` SSBO.
	StorageBufferLoadUint,   ///< Load `uint` element at `uint(max(index, 0))` as `float` from a `uint[]` SSBO.
	RepeatLoop,              ///< Counted Vulkan 1.0 structured loop over `CompositeNodeDef` named by `groupName`.
	FloatMod,                ///< Modulo `a - b * floor(a / max(abs(b), 1e-6))`.
	FloatAtan2,              ///< Two-argument arctangent `atan2(y, x)`.
	Vec3Refract,             ///< Snell refraction `refract(incident, normal, eta)`.
	DdxFloat,                ///< Screen-space X derivative `dFdx(value)` (`float`, fragment-only).
	DdyFloat,                ///< Screen-space Y derivative `dFdy(value)` (`float`, fragment-only).
	FloatAcos,               ///< Inverse cosine `acos(clamp(x, -1, 1))`.

	// Additional standard scalar & vec3 math primitives.
	FloatTan,                ///< Tangent `tan(x)`.
	FloatAsin,               ///< Inverse sine `asin(clamp(x, -1, 1))`.
	FloatAtan,               ///< Arctangent `atan(x)`.
	FloatCeil,               ///< Ceiling `ceil(x)`.
	FloatRound,              ///< Round-to-nearest-even `roundEven(x)`.
	FloatSign,               ///< Sign `sign(x)` (`-1`, `0`, `+1`).
	Vec3Distance,            ///< Euclidean distance `distance(a, b)` (`float`).
	Vec3Project,             ///< Projection of `a` onto `b` (`b * dot(a,b)/max(dot(b,b), 1e-12)`).
	Vec3Floor,               ///< Component-wise `floor(v)`.
	Vec3Fract,               ///< Component-wise `fract(v)`.
	Vec3Abs,                 ///< Component-wise `abs(v)`.
	Vec3Min,                 ///< Component-wise `min(a, b)`.
	Vec3Max,                 ///< Component-wise `max(a, b)`.
	Vec3Clamp,               ///< Component-wise `clamp(v, lo, hi)`.
	Vec3Smoothstep,          ///< Component-wise `smoothstep(edge0, edge1, x)`.
};

/** @brief One static port of a built-in node kind: a stable name and a payload type. */
struct PortDeclaration {
	std::string_view name; ///< Stable identifier used by serialization and the UI.
	PortType type;         ///< The payload that may be connected here.
};

/** @brief One port of a user-supplied `CompositeNodeDef` (owning name). */
struct DynamicPort {
	std::string name;              ///< Stable port name inside the group definition.
	PortType type = PortType::Float; ///< Payload type carried by this port.

	/** @brief Member-wise equality - used by the JSON round-trip test. */
	bool operator==(const DynamicPort&) const = default;
};

/**
 * @brief Static description of one node kind.
 *
 * Instances live in the registry's static table; a `Node` stores only the kind and
 * its parameters, so adding a kind never changes the serialized format.
 */
struct NodeType {
	NodeKind kind;   ///< The kind this row describes.
	std::string_view labelKey; ///< Localisation key for the UI caption - never a caption.
	std::span<const PortDeclaration> inputs;  ///< Input ports, indexed by `Link::toPort`.
	std::span<const PortDeclaration> outputs; ///< Output ports, indexed by `Link::fromPort`.
};

/** @brief One instance of a node kind. */
struct Node {
	std::uint32_t id = 0;               ///< Unique within the graph; links reference it.
	NodeKind kind = NodeKind::Constant; ///< What it computes.
	/** @brief Literal operands; e.g. `Constant` RGBA, `UniformParam` `[index, d0..d3]`. */
	std::vector<float> parameters;
	/** @brief Target `CompositeNodeDef::name` when `kind == NodeKind::GroupInstance`. */
	std::string groupName;

	/** @brief Member-wise equality - what the JSON round-trip test compares. */
	bool operator==(const Node&) const = default;
};

/** @brief A connection from one node's output port to another node's input port. */
struct Link {
	std::uint32_t fromNode = 0; ///< Source node id.
	std::uint8_t fromPort = 0;  ///< Source output port index.
	std::uint32_t toNode = 0;   ///< Destination node id.
	std::uint8_t toPort = 0;    ///< Destination input port index.

	/** @brief Member-wise equality. */
	bool operator==(const Link&) const = default;
};

/**
 * @brief A reusable user-supplied composite node group.
 *
 * Its internal graph may reference built-in nodes as well as other
 * `CompositeNodeDef` entries via `NodeKind::GroupInstance` (cycles are rejected
 * by `validateGraph()`). `flattenGraph()` expands every instance inline before
 * SPIR-V emission, so composite groups carry zero runtime call overhead.
 */
struct CompositeNodeDef {
	std::string name;                 ///< Unique group name referenced by `Node::groupName`.
	std::vector<DynamicPort> inputs;  ///< Exposed input ports (`GroupInput` outputs).
	std::vector<DynamicPort> outputs; ///< Exposed output ports (`GroupOutput` inputs).
	std::vector<Node> nodes;          ///< Internal nodes.
	std::vector<Link> links;          ///< Internal links.

	/** @brief Member-wise equality - preserved across JSON round-trips. */
	bool operator==(const CompositeNodeDef&) const = default;
};

/** @brief A complete shader description: nodes, links and optional composite groups. */
struct Graph {
	std::vector<Node> nodes;              ///< Every top-level node, in stable id order.
	std::vector<Link> links;              ///< Every top-level connection.
	std::vector<CompositeNodeDef> groups; ///< User-supplied reusable composite node groups.

	/** @brief Member-wise equality - what a serialization round-trip must preserve. */
	bool operator==(const Graph&) const = default;
};

}
#endif // SPIRV_GRAPH_GRAPH_HPP
