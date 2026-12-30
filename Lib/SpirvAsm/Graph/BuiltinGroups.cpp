/**
 * @file BuiltinGroups.cpp
 * @brief Pure-graph definitions of Lotte's reusable PBR, shadow, noise and fog groups.
 */
#include "BuiltinGroups.hpp"
#include "NodeRegistry.hpp"
#include <algorithm>
#include <cstdint>
#include <utility>
#include <vector>

namespace Spirv::Graph::Builtins {
namespace {

constexpr float kPi = 3.141592653589793f;
constexpr float kPiInverse = 0.3183098861837907f;
constexpr float kMinRoughness = 0.045f;
constexpr float kDielectricF0 = 0.04f;
constexpr float kLambertExponent = 1.0f;

/** @brief Lightweight handle representing one `(nodeId, outPort)` value while assembling graphs. */
struct Ref {
	std::uint32_t node = 0;
	std::uint8_t port = 0;
};

/** @brief Tiny helper eliminating manual node IDs and link bookkeeping inside builders. */
struct Builder {
	std::vector<Node>& nodes;
	std::vector<Link>& links;
	std::uint32_t nextId = 1;

	std::uint32_t add(NodeKind kind, std::vector<float> params = {}, std::string groupName = {})
	{
		const std::uint32_t id = nextId++;
		nodes.push_back(Node{id, kind, std::move(params), std::move(groupName)});
		return id;
	}

	void wire(Ref src, std::uint32_t dstNode, std::uint8_t dstPort)
	{
		links.push_back(Link{src.node, src.port, dstNode, dstPort});
	}

	Ref call(NodeKind kind, std::initializer_list<Ref> inputs,
			std::vector<float> params = {}, std::string groupName = {})
	{
		const std::uint32_t id = add(kind, std::move(params), std::move(groupName));
		std::uint8_t p = 0;
		for (const Ref& in : inputs) {
			if (in.node != 0) {
				wire(in, id, p);
			}
			++p;
		}
		return Ref{id, 0};
	}

	Ref groupCall(const char* name, std::initializer_list<Ref> inputs)
	{
		return call(NodeKind::GroupInstance, inputs, {}, name);
	}

	// Literals.
	Ref cFloat(float v) { return Ref{add(NodeKind::ConstantFloat, {v}), 0}; }
	Ref cVec2(float x, float y) { return Ref{add(NodeKind::ConstantVec2, {x, y}), 0}; }
	Ref cVec3(float x, float y, float z) { return Ref{add(NodeKind::ConstantVec3, {x, y, z}), 0}; }
	Ref cVec4(float x, float y, float z, float w)
	{
		return Ref{add(NodeKind::Constant, {x, y, z, w}), 0};
	}

	// Scalar math.
	Ref fAdd(Ref a, Ref b) { return call(NodeKind::FloatAdd, {a, b}); }
	Ref fSub(Ref a, Ref b) { return call(NodeKind::FloatSubtract, {a, b}); }
	Ref fMul(Ref a, Ref b) { return call(NodeKind::FloatMultiply, {a, b}); }
	Ref fDiv(Ref a, Ref b) { return call(NodeKind::FloatDivide, {a, b}); }
	Ref fMin(Ref a, Ref b) { return call(NodeKind::FloatMin, {a, b}); }
	Ref fMax(Ref a, Ref b) { return call(NodeKind::FloatMax, {a, b}); }
	Ref fClamp(Ref v, Ref lo, Ref hi) { return call(NodeKind::FloatClamp, {v, lo, hi}); }
	Ref fMix(Ref a, Ref b, Ref t) { return call(NodeKind::FloatMix, {a, b, t}); }
	Ref fPow(Ref b, Ref e) { return call(NodeKind::FloatPower, {b, e}); }
	Ref fSqrt(Ref v) { return call(NodeKind::FloatSqrt, {v}); }
	Ref fRsqrt(Ref v) { return call(NodeKind::FloatRsqrt, {v}); }
	Ref fExp(Ref v) { return call(NodeKind::FloatExp, {v}); }
	Ref fExp2(Ref v) { return call(NodeKind::FloatExp2, {v}); }
	Ref fLog(Ref v) { return call(NodeKind::FloatLog, {v}); }
	Ref fAbs(Ref v) { return call(NodeKind::FloatAbs, {v}); }
	Ref fSin(Ref v) { return call(NodeKind::FloatSin, {v}); }
	Ref fCos(Ref v) { return call(NodeKind::FloatCos, {v}); }
	Ref fAcos(Ref v) { return call(NodeKind::FloatAcos, {v}); }
	Ref fTan(Ref v) { return call(NodeKind::FloatTan, {v}); }
	Ref fAsin(Ref v) { return call(NodeKind::FloatAsin, {v}); }
	Ref fAtan(Ref v) { return call(NodeKind::FloatAtan, {v}); }
	Ref fAtan2(Ref y, Ref x) { return call(NodeKind::FloatAtan2, {y, x}); }
	Ref fCeil(Ref v) { return call(NodeKind::FloatCeil, {v}); }
	Ref fRound(Ref v) { return call(NodeKind::FloatRound, {v}); }
	Ref fSign(Ref v) { return call(NodeKind::FloatSign, {v}); }
	Ref fMod(Ref a, Ref b) { return call(NodeKind::FloatMod, {a, b}); }
	Ref fFloor(Ref v) { return call(NodeKind::FloatFloor, {v}); }
	Ref fFract(Ref v) { return call(NodeKind::FloatFract, {v}); }
	Ref fNeg(Ref v) { return call(NodeKind::FloatNegate, {v}); }
	Ref fOneMinus(Ref v) { return call(NodeKind::FloatOneMinus, {v}); }
	Ref fLt(Ref a, Ref b) { return call(NodeKind::FloatLessThan, {a, b}); }
	Ref fSel(Ref cond, Ref t, Ref f) { return call(NodeKind::FloatSelect, {cond, t, f}); }
	Ref fSat(Ref v) { return fClamp(v, cFloat(0.0f), cFloat(1.0f)); }
	Ref ddxF(Ref v) { return call(NodeKind::DdxFloat, {v}); }
	Ref ddyF(Ref v) { return call(NodeKind::DdyFloat, {v}); }
	Ref ddx3(Ref v) { return call(NodeKind::DdxVec3, {v}); }
	Ref ddy3(Ref v) { return call(NodeKind::DdyVec3, {v}); }

	// Vector math.
	Ref v2(Ref x, Ref y) { return call(NodeKind::CombineVec2, {x, y}); }
	Ref v3(Ref x, Ref y, Ref z) { return call(NodeKind::CombineVec3, {x, y, z}); }
	Ref v4(Ref x, Ref y, Ref z, Ref w) { return call(NodeKind::CombineVec4, {x, y, z, w}); }
	Ref sep2(Ref v) { return call(NodeKind::SeparateVec2, {v}); }
	Ref sep3(Ref v) { return call(NodeKind::SeparateVec3, {v}); }
	Ref sep4(Ref v) { return call(NodeKind::SeparateVec4, {v}); }
	Ref v3Add(Ref a, Ref b) { return call(NodeKind::Vec3Add, {a, b}); }
	Ref v3Sub(Ref a, Ref b) { return call(NodeKind::Vec3Subtract, {a, b}); }
	Ref v3Mul(Ref a, Ref b) { return call(NodeKind::Vec3Multiply, {a, b}); }
	Ref v3Scale(Ref v, Ref s) { return call(NodeKind::Vec3Scale, {v, s}); }
	Ref v3Mix(Ref a, Ref b, Ref t) { return call(NodeKind::Vec3Mix, {a, b, t}); }
	Ref v3Dot(Ref a, Ref b) { return call(NodeKind::Vec3Dot, {a, b}); }
	Ref v3Cross(Ref a, Ref b) { return call(NodeKind::Vec3Cross, {a, b}); }
	Ref v3Norm(Ref v) { return call(NodeKind::Vec3Normalize, {v}); }
	Ref v3Reflect(Ref inc, Ref n) { return call(NodeKind::Vec3Reflect, {inc, n}); }
	Ref v3Refract(Ref inc, Ref n, Ref eta) { return call(NodeKind::Vec3Refract, {inc, n, eta}); }
	Ref v3Sel(Ref cond, Ref t, Ref f) { return call(NodeKind::Vec3Select, {cond, t, f}); }
	Ref v3Len(Ref v) { return call(NodeKind::Vec3Length, {v}); }
	Ref v3Dist(Ref a, Ref b) { return call(NodeKind::Vec3Distance, {a, b}); }
	Ref v3Floor(Ref v) { return call(NodeKind::Vec3Floor, {v}); }
	Ref v3Fract(Ref v) { return call(NodeKind::Vec3Fract, {v}); }
	Ref v3Abs(Ref v) { return call(NodeKind::Vec3Abs, {v}); }
	Ref v3Min(Ref a, Ref b) { return call(NodeKind::Vec3Min, {a, b}); }
	Ref v3Max(Ref a, Ref b) { return call(NodeKind::Vec3Max, {a, b}); }
	Ref v3Clamp(Ref v, Ref lo, Ref hi) { return call(NodeKind::Vec3Clamp, {v, lo, hi}); }
	Ref v3Smoothstep(Ref e0, Ref e1, Ref x) { return call(NodeKind::Vec3Smoothstep, {e0, e1, x}); }
	Ref v3Sat(Ref v)
	{
		const Ref s = sep3(v);
		return v3(fSat(s), fSat(Ref{s.node, 1}), fSat(Ref{s.node, 2}));
	}
	Ref v3NormalizeOr(Ref v, Ref fallback)
	{
		const Ref lenSq = v3Dot(v, v);
		const Ref tiny = fLt(lenSq, cFloat(1e-20f));
		const Ref norm = v3Scale(v, fRsqrt(lenSq));
		return v3Sel(tiny, fallback, norm);
	}
};

} // namespace

CompositeNodeDef ggxAlphaGroup()
{
	CompositeNodeDef def;
	def.name = "Lotte.Pbr.GgxAlpha";
	def.inputs = {{"roughness", PortType::Float}};
	def.outputs = {{"alpha", PortType::Float}};
	Builder b{def.nodes, def.links};
	const std::uint32_t in = b.add(NodeKind::GroupInput);
	const std::uint32_t out = b.add(NodeKind::GroupOutput);
	const Ref c = b.fClamp(Ref{in, 0}, b.cFloat(kMinRoughness), b.cFloat(1.0f));
	b.wire(b.fMul(c, c), out, 0);
	return def;
}

CompositeNodeDef distributionGgxGroup()
{
	CompositeNodeDef def;
	def.name = "Lotte.Pbr.DistributionGgx";
	def.inputs = {{"nDotH", PortType::Float}, {"alpha", PortType::Float}};
	def.outputs = {{"d", PortType::Float}};
	Builder b{def.nodes, def.links};
	const std::uint32_t in = b.add(NodeKind::GroupInput);
	const std::uint32_t out = b.add(NodeKind::GroupOutput);
	const Ref nDotH{in, 0};
	const Ref alpha{in, 1};
	const Ref a2 = b.fMul(alpha, alpha);
	const Ref dTerm = b.fAdd(b.fMul(b.fMul(nDotH, nDotH), b.fSub(a2, b.cFloat(1.0f))),
			b.cFloat(1.0f));
	const Ref denom = b.fMax(b.fMul(b.cFloat(kPi), b.fMul(dTerm, dTerm)), b.cFloat(1e-8f));
	b.wire(b.fDiv(a2, denom), out, 0);
	return def;
}

CompositeNodeDef visibilitySmithGgxGroup()
{
	CompositeNodeDef def;
	def.name = "Lotte.Pbr.VisibilitySmithGgx";
	def.inputs = {{"nDotV", PortType::Float}, {"nDotL", PortType::Float}, {"alpha", PortType::Float}};
	def.outputs = {{"vis", PortType::Float}};
	Builder b{def.nodes, def.links};
	const std::uint32_t in = b.add(NodeKind::GroupInput);
	const std::uint32_t out = b.add(NodeKind::GroupOutput);
	const Ref nDotV{in, 0};
	const Ref nDotL{in, 1};
	const Ref alpha{in, 2};
	const Ref a2 = b.fMul(alpha, alpha);
	const Ref oma2 = b.fSub(b.cFloat(1.0f), a2);
	const Ref vSq = b.fAdd(b.fMul(b.fMul(nDotV, nDotV), oma2), a2);
	const Ref lSq = b.fAdd(b.fMul(b.fMul(nDotL, nDotL), oma2), a2);
	const Ref denom = b.fMax(b.fAdd(b.fMul(nDotL, b.fSqrt(vSq)), b.fMul(nDotV, b.fSqrt(lSq))),
			b.cFloat(1e-6f));
	b.wire(b.fDiv(b.cFloat(0.5f), denom), out, 0);
	return def;
}

CompositeNodeDef fresnelSchlickRgbGroup()
{
	CompositeNodeDef def;
	def.name = "Lotte.Pbr.FresnelSchlickRgb";
	def.inputs = {{"vDotH", PortType::Float}, {"f0", PortType::Vec3}};
	def.outputs = {{"fresnel", PortType::Vec3}};
	Builder b{def.nodes, def.links};
	const std::uint32_t in = b.add(NodeKind::GroupInput);
	const std::uint32_t out = b.add(NodeKind::GroupOutput);
	const Ref vDotH{in, 0};
	const Ref f0{in, 1};
	const Ref om = b.fOneMinus(b.fSat(vDotH));
	const Ref om2 = b.fMul(om, om);
	const Ref om5 = b.fMul(b.fMul(om2, om2), om);
	const Ref oneMinusF0 = b.v3Sub(b.cVec3(1.0f, 1.0f, 1.0f), f0);
	b.wire(b.v3Add(f0, b.v3Scale(oneMinusF0, om5)), out, 0);
	return def;
}

CompositeNodeDef integrateBrdfGroup()
{
	CompositeNodeDef def;
	def.name = "Lotte.Pbr.IntegrateBrdf";
	def.inputs = {{"nDotV", PortType::Float}, {"roughness", PortType::Float}};
	def.outputs = {{"brdf", PortType::Vec2}};
	Builder b{def.nodes, def.links};
	const std::uint32_t in = b.add(NodeKind::GroupInput);
	const std::uint32_t out = b.add(NodeKind::GroupOutput);
	const Ref v = b.fSat(Ref{in, 0});
	const Ref rough = b.fSat(Ref{in, 1});
	// Karis/UE4 split-sum fit: r = rough * c0 + c1
	const Ref rx = b.fAdd(b.fMul(rough, b.cFloat(-1.0f)), b.cFloat(1.0f));
	const Ref ry = b.fAdd(b.fMul(rough, b.cFloat(-0.0275f)), b.cFloat(0.0425f));
	const Ref rz = b.fAdd(b.fMul(rough, b.cFloat(-0.572f)), b.cFloat(1.04f));
	const Ref rw = b.fAdd(b.fMul(rough, b.cFloat(0.022f)), b.cFloat(-0.04f));
	const Ref a004 = b.fAdd(
			b.fMul(b.fMin(b.fMul(rx, rx), b.fExp2(b.fMul(b.cFloat(-9.28f), v))), rx), ry);
	const Ref x = b.fAdd(b.fMul(b.cFloat(-1.04f), a004), rz);
	const Ref y = b.fAdd(b.fMul(b.cFloat(1.04f), a004), rw);
	b.wire(b.v2(x, y), out, 0);
	return def;
}

CompositeNodeDef specularMultiscatterGroup()
{
	CompositeNodeDef def;
	def.name = "Lotte.Pbr.SpecularMultiscatter";
	def.inputs = {{"f0", PortType::Vec3}, {"brdf", PortType::Vec2}};
	def.outputs = {{"scale", PortType::Vec3}};
	Builder b{def.nodes, def.links};
	const std::uint32_t in = b.add(NodeKind::GroupInput);
	const std::uint32_t out = b.add(NodeKind::GroupOutput);
	const Ref f0 = b.v3Sat(Ref{in, 0});
	const Ref brdf = b.sep2(Ref{in, 1});
	const Ref energy = b.fMax(b.fAdd(brdf, Ref{brdf.node, 1}), b.cFloat(0.05f));
	const Ref gain = b.fSub(b.fDiv(b.cFloat(1.0f), energy), b.cFloat(1.0f));
	b.wire(b.v3Add(b.cVec3(1.0f, 1.0f, 1.0f), b.v3Scale(f0, gain)), out, 0);
	return def;
}

CompositeNodeDef multiBounceAoGroup()
{
	CompositeNodeDef def;
	def.name = "Lotte.Pbr.MultiBounceAO";
	def.inputs = {{"occlusion", PortType::Float}, {"albedo", PortType::Vec3}};
	def.outputs = {{"aoRgb", PortType::Vec3}};
	Builder b{def.nodes, def.links};
	const std::uint32_t in = b.add(NodeKind::GroupInput);
	const std::uint32_t out = b.add(NodeKind::GroupOutput);
	const Ref ao = b.fSat(Ref{in, 0});
	const Ref r = b.v3Sat(Ref{in, 1});
	// Jimenez et al. 2016 coloured multi-bounce cubic, normalized so ao=1 returns 1.
	const Ref a = b.v3Sub(b.v3Scale(r, b.cFloat(2.0404f)), b.cVec3(0.3324f, 0.3324f, 0.3324f));
	const Ref bb = b.v3Add(b.v3Scale(r, b.cFloat(-4.7951f)), b.cVec3(0.6417f, 0.6417f, 0.6417f));
	const Ref c = b.v3Add(b.v3Scale(r, b.cFloat(2.7552f)), b.cVec3(0.6903f, 0.6903f, 0.6903f));
	const Ref open = b.v3Add(b.v3Add(a, bb), c);
	const Ref num = b.v3Scale(b.v3Add(b.v3Scale(b.v3Add(b.v3Scale(a, ao), bb), ao), c), ao);
	const Ref ns = b.sep3(num);
	const Ref os = b.sep3(open);
	const Ref ox = b.fSat(b.fDiv(ns, b.fMax(os, b.cFloat(1e-5f))));
	const Ref oy = b.fSat(b.fDiv(Ref{ns.node, 1}, b.fMax(Ref{os.node, 1}, b.cFloat(1e-5f))));
	const Ref oz = b.fSat(b.fDiv(Ref{ns.node, 2}, b.fMax(Ref{os.node, 2}, b.cFloat(1e-5f))));
	b.wire(b.v3(ox, oy, oz), out, 0);
	return def;
}

CompositeNodeDef horizonFadeGroup()
{
	CompositeNodeDef def;
	def.name = "Lotte.Pbr.HorizonFade";
	def.inputs = {{"reflection", PortType::Vec3}, {"geometricNormal", PortType::Vec3}};
	def.outputs = {{"fade", PortType::Float}};
	Builder b{def.nodes, def.links};
	const std::uint32_t in = b.add(NodeKind::GroupInput);
	const std::uint32_t out = b.add(NodeKind::GroupOutput);
	const Ref h = b.fSat(b.fAdd(b.cFloat(1.0f), b.v3Dot(Ref{in, 0}, Ref{in, 1})));
	b.wire(b.fMul(h, h), out, 0);
	return def;
}

CompositeNodeDef specularOcclusionGroup()
{
	CompositeNodeDef def;
	def.name = "Lotte.Pbr.SpecularOcclusion";
	def.inputs = {{"nDotV", PortType::Float}, {"ao", PortType::Float}, {"roughness", PortType::Float}};
	def.outputs = {{"specAo", PortType::Float}};
	Builder b{def.nodes, def.links};
	const std::uint32_t in = b.add(NodeKind::GroupInput);
	const std::uint32_t out = b.add(NodeKind::GroupOutput);
	const Ref v = b.fSat(Ref{in, 0});
	const Ref ao = b.fSat(Ref{in, 1});
	const Ref rough = b.fSat(Ref{in, 2});
	const Ref expVal = b.fExp2(b.fSub(b.fMul(b.cFloat(-16.0f), rough), b.cFloat(1.0f)));
	const Ref specAo = b.fSat(b.fAdd(b.fSub(b.fPow(b.fAdd(v, ao), expVal), b.cFloat(1.0f)), ao));
	b.wire(specAo, out, 0);
	return def;
}

CompositeNodeDef blendDetailNormalRnmGroup()
{
	CompositeNodeDef def;
	def.name = "Lotte.Pbr.BlendDetailNormalRnm";
	def.inputs = {{"base", PortType::Vec3}, {"detail", PortType::Vec3}, {"strength", PortType::Float}};
	def.outputs = {{"normal", PortType::Vec3}};
	Builder b{def.nodes, def.links};
	const std::uint32_t in = b.add(NodeKind::GroupInput);
	const std::uint32_t out = b.add(NodeKind::GroupOutput);
	const Ref flat = b.cVec3(0.0f, 0.0f, 1.0f);
	const Ref baseN = b.v3NormalizeOr(Ref{in, 0}, flat);
	const Ref detailN = b.v3NormalizeOr(Ref{in, 1}, flat);
	const Ref strength = b.fSat(Ref{in, 2});
	const Ref u = b.v3NormalizeOr(b.v3Mix(flat, detailN, strength), flat);
	const Ref bs = b.sep3(baseN);
	const Ref us = b.sep3(u);
	const Ref t = b.v3(bs, Ref{bs.node, 1}, b.fAdd(Ref{bs.node, 2}, b.cFloat(1.0f)));
	const Ref mirrored = b.v3(b.fNeg(us), b.fNeg(Ref{us.node, 1}), Ref{us.node, 2});
	const Ref tz = b.fAdd(Ref{bs.node, 2}, b.cFloat(1.0f));
	const Ref r = b.v3Sub(b.v3Scale(t, b.v3Dot(t, mirrored)), b.v3Scale(mirrored, tz));
	b.wire(b.v3NormalizeOr(r, baseN), out, 0);
	return def;
}

CompositeNodeDef interleavedGradientNoiseGroup()
{
	CompositeNodeDef def;
	def.name = "Lotte.Noise.InterleavedGradient";
	def.inputs = {{"screenPos", PortType::Vec2}, {"frameSeed", PortType::Float}};
	def.outputs = {{"noise", PortType::Float}};
	Builder b{def.nodes, def.links};
	const std::uint32_t in = b.add(NodeKind::GroupInput);
	const std::uint32_t out = b.add(NodeKind::GroupOutput);
	const Ref sp = b.sep2(Ref{in, 0});
	const Ref frameOffset = b.fMul(Ref{in, 1}, b.cFloat(0.61803398875f));
	const Ref inner = b.fAdd(
			b.fAdd(b.fMul(sp, b.cFloat(0.06711056f)),
					b.fMul(Ref{sp.node, 1}, b.cFloat(0.00583715f))),
			frameOffset);
	b.wire(b.fFract(b.fMul(b.cFloat(52.9829189f), b.fFract(inner))), out, 0);
	return def;
}

CompositeNodeDef distanceFogGroup()
{
	CompositeNodeDef def;
	def.name = "Lotte.Forward.DistanceFog";
	def.inputs = {
		{"radiance", PortType::Vec3},
		{"fogColour", PortType::Vec3},
		{"fogDensity", PortType::Float},
		{"distance", PortType::Float},
	};
	def.outputs = {{"litRadiance", PortType::Vec3}, {"fogAmount", PortType::Float}};
	Builder b{def.nodes, def.links};
	const std::uint32_t in = b.add(NodeKind::GroupInput);
	const std::uint32_t out = b.add(NodeKind::GroupOutput);
	const Ref d = b.fMax(Ref{in, 3}, b.cFloat(0.0f));
	const Ref density = b.fMax(Ref{in, 2}, b.cFloat(0.0f));
	const Ref rawFog = b.fMul(b.fOneMinus(b.fExp(b.fNeg(b.fMul(d, density)))), b.cFloat(0.35f));
	const Ref amount = b.fSat(rawFog);
	b.wire(b.v3Mix(Ref{in, 0}, Ref{in, 1}, amount), out, 0);
	b.wire(amount, out, 1);
	return def;
}

CompositeNodeDef shadowVisibility2x2PcfGroup()
{
	CompositeNodeDef def;
	def.name = "Lotte.Shadow.DirectionalPcf2x2";
	def.inputs = {
		{"shadowMap", PortType::Texture2D},
		{"lightViewProjection", PortType::Mat4},
		{"shadowParameters", PortType::Vec4},
		{"worldPos", PortType::Vec3},
		{"nDotL", PortType::Float},
	};
	def.outputs = {{"visibility", PortType::Float}};
	Builder b{def.nodes, def.links};
	const std::uint32_t in = b.add(NodeKind::GroupInput);
	const std::uint32_t out = b.add(NodeKind::GroupOutput);
	const Ref shadowMap{in, 0};
	const Ref lightVp{in, 1};
	const Ref sp = b.sep4(Ref{in, 2});
	const Ref enabled{sp.node, 0};
	const Ref texel = b.fMax(Ref{sp.node, 1}, b.cFloat(1e-6f));
	const Ref normalBias = b.fMax(Ref{sp.node, 2}, b.cFloat(0.0f));
	const Ref slopeBias = b.fMax(Ref{sp.node, 3}, b.cFloat(0.0f));
	const Ref worldPos{in, 3};
	const Ref nDotL = b.fSat(Ref{in, 4});

	const Ref wp = b.sep3(worldPos);
	const Ref clip = b.call(NodeKind::Mat4MulVec4,
			{lightVp, b.v4(wp, Ref{wp.node, 1}, Ref{wp.node, 2}, b.cFloat(1.0f))});
	const Ref cs = b.sep4(clip);
	const Ref cw{cs.node, 3};
	const Ref safeW = b.fMax(cw, b.cFloat(1e-6f));
	const Ref invW = b.fDiv(b.cFloat(1.0f), safeW);
	const Ref ux = b.fAdd(b.fMul(b.fMul(cs, invW), b.cFloat(0.5f)), b.cFloat(0.5f));
	const Ref uy = b.fAdd(b.fMul(b.fMul(Ref{cs.node, 1}, invW), b.cFloat(0.5f)), b.cFloat(0.5f));
	const Ref rz = b.fMul(Ref{cs.node, 2}, invW);

	const Ref bias = b.fAdd(normalBias, b.fMul(slopeBias, b.fOneMinus(nDotL)));
	const Ref compare = b.fSub(rz, bias);
	const Ref lod0 = b.cFloat(0.0f);

	// 2x2 bilinear-weighted PCF around clamped texel centre.
	const Ref maxCoord = b.fSub(b.fDiv(b.cFloat(1.0f), texel), b.cFloat(1.0f));
	const Ref tx = b.fClamp(b.fSub(b.fDiv(ux, texel), b.cFloat(0.5f)), b.cFloat(0.0f), maxCoord);
	const Ref ty = b.fClamp(b.fSub(b.fDiv(uy, texel), b.cFloat(0.5f)), b.cFloat(0.0f), maxCoord);
	const Ref bx = b.fFloor(tx);
	const Ref by = b.fFloor(ty);
	const Ref fx = b.fSub(tx, bx);
	const Ref fy = b.fSub(ty, by);

	const auto tap = [&](float ox, float oy, Ref weight) {
		const Ref su = b.fMul(b.fAdd(b.fAdd(bx, b.cFloat(ox)), b.cFloat(0.5f)), texel);
		const Ref sv = b.fMul(b.fAdd(b.fAdd(by, b.cFloat(oy)), b.cFloat(0.5f)), texel);
		const Ref sample = b.call(NodeKind::TextureSampleLod, {shadowMap, b.v2(su, sv), lod0});
		const Ref stored = b.sep4(sample);
		// lit = compare <= stored ? 1 : 0  <=>  !(stored < compare)
		const Ref lit = b.fOneMinus(b.fLt(stored, compare));
		return b.fMul(weight, lit);
	};
	const Ref omFx = b.fOneMinus(fx);
	const Ref omFy = b.fOneMinus(fy);
	const Ref pcf = b.fAdd(
			b.fAdd(tap(0.0f, 0.0f, b.fMul(omFx, omFy)), tap(1.0f, 0.0f, b.fMul(fx, omFy))),
			b.fAdd(tap(0.0f, 1.0f, b.fMul(omFx, fy)), tap(1.0f, 1.0f, b.fMul(fx, fy))));

	// Outside light frustum, behind light, or shadows disabled -> visibility 1.0.
	const Ref inX = b.fMul(b.fOneMinus(b.fLt(ux, b.cFloat(0.0f))),
			b.fOneMinus(b.fLt(b.cFloat(1.0f), ux)));
	const Ref inY = b.fMul(b.fOneMinus(b.fLt(uy, b.cFloat(0.0f))),
			b.fOneMinus(b.fLt(b.cFloat(1.0f), uy)));
	const Ref inZ = b.fMul(b.fOneMinus(b.fLt(rz, b.cFloat(0.0f))),
			b.fOneMinus(b.fLt(b.cFloat(1.0f), rz)));
	const Ref validW = b.fLt(b.cFloat(0.0f), cw);
	const Ref validEn = b.fLt(b.cFloat(0.5f), enabled);
	const Ref active = b.fMul(b.fMul(b.fMul(inX, inY), b.fMul(inZ, validW)), validEn);
	b.wire(b.fSel(active, pcf, b.cFloat(1.0f)), out, 0);
	return def;
}

CompositeNodeDef shadowVisibilityCascaded2x2PcfGroup()
{
	CompositeNodeDef def;
	def.name = "Lotte.Shadow.CascadedPcf2x2";
	def.inputs = {
		{"shadowMap", PortType::Texture2D},
		{"lightViewProjection0", PortType::Mat4},
		{"lightViewProjection1", PortType::Mat4},
		{"lightViewProjection2", PortType::Mat4},
		{"shadowParameters", PortType::Vec4},
		{"shadowCascadeSplits", PortType::Vec4},
		{"shadowAtlas", PortType::Vec4},
		{"worldPos", PortType::Vec3},
		{"cameraPos", PortType::Vec3},
		{"nDotL", PortType::Float},
	};
	def.outputs = {{"visibility", PortType::Float}};
	Builder b{def.nodes, def.links};
	const std::uint32_t in = b.add(NodeKind::GroupInput);
	const std::uint32_t out = b.add(NodeKind::GroupOutput);

	const Ref shadowMap{in, 0};
	const Ref vp0{in, 1};
	const Ref vp1{in, 2};
	const Ref vp2{in, 3};
	const Ref sp = b.sep4(Ref{in, 4});
	const Ref enabled = sp;
	const Ref texel = b.fMax(Ref{sp.node, 1}, b.cFloat(1e-6f));
	const Ref normalBias = b.fMax(Ref{sp.node, 2}, b.cFloat(0.0f));
	const Ref slopeBias = b.fMax(Ref{sp.node, 3}, b.cFloat(0.0f));
	const Ref splits = b.sep4(Ref{in, 5});
	const Ref split0 = splits;
	const Ref split1{splits.node, 1};
	const Ref countRaw{splits.node, 2};
	const Ref atlas = b.sep4(Ref{in, 6});
	const Ref atlasX = atlas;
	const Ref atlasY{atlas.node, 1};
	const Ref worldPos{in, 7};
	const Ref cameraPos{in, 8};
	const Ref nDotL = b.fSat(Ref{in, 9});

	// Cascade selection matching `lambert_core.frag.hlsl::shadowVisibilityPcf`.
	const Ref dist = b.v3Len(b.v3Sub(worldPos, cameraPos));
	const Ref has2 = b.fOneMinus(b.fLt(countRaw, b.cFloat(1.5f)));
	const Ref has3 = b.fOneMinus(b.fLt(countRaw, b.cFloat(2.5f)));
	const Ref past0 = b.fOneMinus(b.fLt(dist, split0));
	const Ref past1 = b.fOneMinus(b.fLt(dist, split1));
	const Ref isC1 = b.fMul(has2, past0);
	const Ref isC2 = b.fMul(has3, past1);
	const Ref cascade = b.fSel(isC2, b.cFloat(2.0f), b.fSel(isC1, b.cFloat(1.0f), b.cFloat(0.0f)));

	const Ref wp = b.sep3(worldPos);
	const Ref wp4 = b.v4(wp, Ref{wp.node, 1}, Ref{wp.node, 2}, b.cFloat(1.0f));
	const Ref clip0 = b.call(NodeKind::Mat4MulVec4, {vp0, wp4});
	const Ref clip1 = b.call(NodeKind::Mat4MulVec4, {vp1, wp4});
	const Ref clip2 = b.call(NodeKind::Mat4MulVec4, {vp2, wp4});
	const Ref clip01 = b.call(NodeKind::Vec4Select, {isC1, clip1, clip0});
	const Ref clip = b.call(NodeKind::Vec4Select, {isC2, clip2, clip01});

	const Ref cs = b.sep4(clip);
	const Ref cw{cs.node, 3};
	const Ref invW = b.fDiv(b.cFloat(1.0f), b.fMax(cw, b.cFloat(1e-6f)));
	const Ref ux = b.fAdd(b.fMul(b.fMul(cs, invW), b.cFloat(0.5f)), b.cFloat(0.5f));
	const Ref uy = b.fAdd(b.fMul(b.fMul(Ref{cs.node, 1}, invW), b.cFloat(0.5f)), b.cFloat(0.5f));
	const Ref rz = b.fMul(Ref{cs.node, 2}, invW);

	// Atlas tile transform matching `lambert_core.frag.hlsl::cascadeAtlasTransform`.
	const Ref hasAtlas = b.fMul(b.fOneMinus(b.fLt(atlasX, b.cFloat(0.5f))),
			b.fOneMinus(b.fLt(atlasY, b.cFloat(0.5f))));
	const Ref cols = b.fMax(b.fFloor(b.fAdd(atlasX, b.cFloat(0.5f))), b.cFloat(1.0f));
	const Ref rows = b.fMax(b.fFloor(b.fAdd(atlasY, b.cFloat(0.5f))), b.cFloat(1.0f));
	const Ref col = b.fMod(cascade, cols);
	const Ref row = b.fFloor(b.fDiv(cascade, cols));
	const Ref tileScaleX = b.fSel(hasAtlas, b.fDiv(b.cFloat(1.0f), cols), b.cFloat(1.0f));
	const Ref tileScaleY = b.fSel(hasAtlas, b.fDiv(b.cFloat(1.0f), rows), b.cFloat(1.0f));
	const Ref tileOffX = b.fSel(hasAtlas, b.fMul(col, tileScaleX), b.cFloat(0.0f));
	const Ref tileOffY = b.fSel(hasAtlas,
			b.fMul(b.fSub(b.fSub(rows, b.cFloat(1.0f)), row), tileScaleY), b.cFloat(0.0f));

	const Ref bias = b.fAdd(normalBias, b.fMul(slopeBias, b.fOneMinus(nDotL)));
	const Ref compare = b.fSub(rz, bias);
	const Ref lod0 = b.cFloat(0.0f);

	const Ref maxCoord = b.fSub(b.fDiv(b.cFloat(1.0f), texel), b.cFloat(1.0f));
	const Ref tx = b.fClamp(b.fSub(b.fDiv(ux, texel), b.cFloat(0.5f)), b.cFloat(0.0f), maxCoord);
	const Ref ty = b.fClamp(b.fSub(b.fDiv(uy, texel), b.cFloat(0.5f)), b.cFloat(0.0f), maxCoord);
	const Ref bx = b.fFloor(tx);
	const Ref by = b.fFloor(ty);
	const Ref fx = b.fSub(tx, bx);
	const Ref fy = b.fSub(ty, by);

	const auto tap = [&](float ox, float oy, Ref weight) {
		const Ref su = b.fMul(b.fAdd(b.fAdd(bx, b.cFloat(ox)), b.cFloat(0.5f)), texel);
		const Ref sv = b.fMul(b.fAdd(b.fAdd(by, b.cFloat(oy)), b.cFloat(0.5f)), texel);
		const Ref au = b.fAdd(tileOffX, b.fMul(su, tileScaleX));
		const Ref av = b.fAdd(tileOffY, b.fMul(sv, tileScaleY));
		const Ref stored = b.sep4(b.call(NodeKind::TextureSampleLod, {shadowMap, b.v2(au, av), lod0}));
		const Ref lit = b.fOneMinus(b.fLt(stored, compare));
		return b.fMul(weight, lit);
	};
	const Ref omFx = b.fOneMinus(fx);
	const Ref omFy = b.fOneMinus(fy);
	const Ref pcf = b.fAdd(
			b.fAdd(tap(0.0f, 0.0f, b.fMul(omFx, omFy)), tap(1.0f, 0.0f, b.fMul(fx, omFy))),
			b.fAdd(tap(0.0f, 1.0f, b.fMul(omFx, fy)), tap(1.0f, 1.0f, b.fMul(fx, fy))));

	const Ref inX = b.fMul(b.fOneMinus(b.fLt(ux, b.cFloat(0.0f))),
			b.fOneMinus(b.fLt(b.cFloat(1.0f), ux)));
	const Ref inY = b.fMul(b.fOneMinus(b.fLt(uy, b.cFloat(0.0f))),
			b.fOneMinus(b.fLt(b.cFloat(1.0f), uy)));
	const Ref inZ = b.fMul(b.fOneMinus(b.fLt(rz, b.cFloat(0.0f))),
			b.fOneMinus(b.fLt(b.cFloat(1.0f), rz)));
	const Ref validW = b.fLt(b.cFloat(0.0f), cw);
	const Ref validEn = b.fLt(b.cFloat(0.5f), enabled);
	const Ref active = b.fMul(b.fMul(b.fMul(inX, inY), b.fMul(inZ, validW)), validEn);
	b.wire(b.fSel(active, pcf, b.cFloat(1.0f)), out, 0);
	return def;
}

CompositeNodeDef shadeDirectionalPbrGroup()
{
	CompositeNodeDef def;
	def.name = "Lotte.Pbr.ShadeDirectional";
	def.inputs = {
		{"albedo", PortType::Vec3},
		{"metallic", PortType::Float},
		{"roughness", PortType::Float},
		{"ior", PortType::Float},
		{"normal", PortType::Vec3},
		{"viewDir", PortType::Vec3},
		{"lightDir", PortType::Vec3},
		{"lightColour", PortType::Vec3},
		{"ambient", PortType::Vec3},
		{"occlusion", PortType::Float},
		{"shadowVisibility", PortType::Float},
		{"ambientShadowStrength", PortType::Float},
	};
	def.outputs = {
		{"radiance", PortType::Vec3},
		{"ambientContribution", PortType::Vec3},
	};
	Builder b{def.nodes, def.links};
	const std::uint32_t in = b.add(NodeKind::GroupInput);
	const std::uint32_t out = b.add(NodeKind::GroupOutput);

	const Ref albedo = b.v3Sat(Ref{in, 0});
	const Ref metallic = b.fSat(Ref{in, 1});
	const Ref roughness = b.fClamp(Ref{in, 2}, b.cFloat(kMinRoughness), b.cFloat(1.0f));
	const Ref ior = b.fMax(Ref{in, 3}, b.cFloat(1.0f));
	const Ref n = b.v3NormalizeOr(Ref{in, 4}, b.cVec3(0.0f, 1.0f, 0.0f));
	const Ref v = b.v3NormalizeOr(Ref{in, 5}, b.cVec3(0.0f, 0.0f, 1.0f));
	const Ref l = b.v3NormalizeOr(Ref{in, 6}, b.cVec3(0.0f, 1.0f, 0.0f));
	const Ref lightColour{in, 7};
	const Ref ambientIn{in, 8};
	const Ref occlusion{in, 9};
	const Ref vis = b.fSat(Ref{in, 10});
	const Ref ambShadow = b.fSat(Ref{in, 11});

	const Ref h = b.v3NormalizeOr(b.v3Add(v, l), n);
	const Ref nDotL = b.fSat(b.v3Dot(n, l));
	const Ref nDotV = b.fSat(b.v3Dot(n, v));
	const Ref nDotH = b.fSat(b.v3Dot(n, h));
	const Ref vDotH = b.fSat(b.v3Dot(v, h));

	const Ref alpha = b.groupCall("Lotte.Pbr.GgxAlpha", {roughness});
	const Ref d = b.groupCall("Lotte.Pbr.DistributionGgx", {nDotH, alpha});
	const Ref smith = b.groupCall("Lotte.Pbr.VisibilitySmithGgx", {nDotV, nDotL, alpha});

	// F0 from IOR (explicitly preserves kDielectricF0=0.04 at ior=1.5).
	const Ref iorRatio = b.fDiv(b.fSub(ior, b.cFloat(1.0f)), b.fAdd(ior, b.cFloat(1.0f)));
	const Ref iorSq = b.fMax(b.fMul(iorRatio, iorRatio), b.cFloat(0.0f));
	const Ref dieF0 = b.fSel(b.fLt(b.fAbs(b.fSub(ior, b.cFloat(1.5f))), b.cFloat(1e-4f)),
			b.cFloat(kDielectricF0), iorSq);
	const Ref f0Die = b.v3(dieF0, dieF0, dieF0);
	const Ref f0 = b.v3Mix(f0Die, albedo, metallic);

	const Ref fres = b.groupCall("Lotte.Pbr.FresnelSchlickRgb", {vDotH, f0});
	const Ref brdf = b.groupCall("Lotte.Pbr.IntegrateBrdf", {nDotV, roughness});
	const Ref ms = b.groupCall("Lotte.Pbr.SpecularMultiscatter", {f0, brdf});

	const Ref lambert = b.fPow(nDotL, b.cFloat(kLambertExponent));
	const Ref directValid = b.fMul(b.fLt(b.cFloat(0.0f), nDotL), b.fLt(b.cFloat(0.0f), nDotV));
	const Ref specular = b.v3Mul(b.v3Scale(fres, b.fMul(d, smith)), ms);
	const Ref oneMinusF = b.v3Sub(b.cVec3(1.0f, 1.0f, 1.0f), fres);
	const Ref oneMinusM = b.fOneMinus(metallic);
	const Ref diffuse = b.v3Scale(b.v3Mul(oneMinusF, albedo), b.fMul(oneMinusM, b.cFloat(kPiInverse)));
	const Ref directDiff = b.v3Mul(diffuse, b.v3Scale(lightColour, b.fMul(lambert, vis)));
	const Ref directSpec = b.v3Mul(specular, b.v3Scale(lightColour, b.fMul(nDotL, vis)));
	const Ref direct = b.v3Scale(b.v3Add(directDiff, directSpec), directValid);

	// Ambient with hemisphere modulation, shadow weight and coloured multi-bounce AO.
	const Ref ny = Ref{b.sep3(n).node, 1};
	const Ref hemi = b.fAdd(b.cFloat(0.75f), b.fMul(ny, b.cFloat(0.35f)));
	const Ref ambBase = b.v3Scale(b.v3Mul(albedo, b.v3Scale(ambientIn, hemi)), oneMinusM);
	const Ref ambVis = b.fMix(b.cFloat(1.0f), vis, ambShadow);
	const Ref aoRgb = b.groupCall("Lotte.Pbr.MultiBounceAO", {occlusion, albedo});
	const Ref ambContrib = b.v3Mul(b.v3Scale(ambBase, ambVis), aoRgb);

	b.wire(b.v3Add(direct, ambContrib), out, 0);
	b.wire(ambContrib, out, 1);
	return def;
}

CompositeNodeDef refractionDirectionGroup()
{
	CompositeNodeDef def;
	def.name = "Lotte.Pbr.RefractionDirection";
	def.inputs = {
		{"incident", PortType::Vec3},
		{"outwardNormal", PortType::Vec3},
		{"ior", PortType::Float},
	};
	def.outputs = {{"direction", PortType::Vec3}};
	Builder b{def.nodes, def.links};
	const std::uint32_t in = b.add(NodeKind::GroupInput);
	const std::uint32_t out = b.add(NodeKind::GroupOutput);
	const Ref eta = b.fDiv(b.cFloat(1.0f), b.fMax(Ref{in, 2}, b.cFloat(1.0f)));
	const Ref refr = b.v3Refract(Ref{in, 0}, Ref{in, 1}, eta);
	const Ref refl = b.v3Reflect(Ref{in, 0}, Ref{in, 1});
	const Ref tir = b.fLt(b.v3Dot(refr, refr), b.cFloat(1e-8f));
	b.wire(b.v3Sel(tir, refl, refr), out, 0);
	return def;
}

CompositeNodeDef iblCubeFaceUvGroup()
{
	CompositeNodeDef def;
	def.name = "Lotte.Ibl.CubeFaceUv";
	def.inputs = {{"direction", PortType::Vec3}};
	def.outputs = {{"uv", PortType::Vec2}, {"face", PortType::Float}};
	Builder b{def.nodes, def.links};
	const std::uint32_t in = b.add(NodeKind::GroupInput);
	const std::uint32_t out = b.add(NodeKind::GroupOutput);
	const Ref d = b.v3NormalizeOr(Ref{in, 0}, b.cVec3(0.0f, 1.0f, 0.0f));
	const Ref ds = b.sep3(d);
	const Ref dx = ds;
	const Ref dy{ds.node, 1};
	const Ref dz{ds.node, 2};
	const Ref ax = b.fAbs(dx);
	const Ref ay = b.fAbs(dy);
	const Ref az = b.fAbs(dz);

	// Mirror ibl_common.hlsl face selection: major X (0/1), major Y (2/3), major Z (4/5).
	const Ref xGeY = b.fOneMinus(b.fLt(ax, ay));
	const Ref xGeZ = b.fOneMinus(b.fLt(ax, az));
	const Ref isX = b.fMul(xGeY, xGeZ);
	const Ref yGeX = b.fOneMinus(b.fLt(ay, ax));
	const Ref yGeZ = b.fOneMinus(b.fLt(ay, az));
	const Ref isY = b.fMul(b.fOneMinus(isX), b.fMul(yGeX, yGeZ));

	const Ref xNeg = b.fLt(dx, b.cFloat(0.0f));
	const Ref yNeg = b.fLt(dy, b.cFloat(0.0f));
	const Ref zNeg = b.fLt(dz, b.cFloat(0.0f));

	const Ref fx = b.fSel(xNeg, b.cFloat(1.0f), b.cFloat(0.0f));
	const Ref fy = b.fSel(yNeg, b.cFloat(3.0f), b.cFloat(2.0f));
	const Ref fz = b.fSel(zNeg, b.cFloat(5.0f), b.cFloat(4.0f));
	const Ref face = b.fSel(isX, fx, b.fSel(isY, fy, fz));

	const Ref scX = b.fSel(xNeg, dz, b.fNeg(dz));
	const Ref tcX = b.fNeg(dy);
	const Ref scY = dx;
	const Ref tcY = b.fSel(yNeg, b.fNeg(dz), dz);
	const Ref scZ = b.fSel(zNeg, b.fNeg(dx), dx);
	const Ref tcZ = b.fNeg(dy);

	const Ref major = b.fSel(isX, ax, b.fSel(isY, ay, az));
	const Ref inv = b.fDiv(b.cFloat(1.0f), b.fMax(major, b.cFloat(1e-20f)));
	const Ref sc = b.fSel(isX, scX, b.fSel(isY, scY, scZ));
	const Ref tc = b.fSel(isX, tcX, b.fSel(isY, tcY, tcZ));
	const Ref u = b.fMul(b.fAdd(b.fMul(sc, inv), b.cFloat(1.0f)), b.cFloat(0.5f));
	const Ref v = b.fMul(b.fAdd(b.fMul(tc, inv), b.cFloat(1.0f)), b.cFloat(0.5f));

	b.wire(b.v2(u, v), out, 0);
	b.wire(face, out, 1);
	return def;
}

CompositeNodeDef iblEvaluatePrefilteredGroup()
{
	CompositeNodeDef def;
	def.name = "Lotte.Ibl.EvaluatePrefiltered";
	def.inputs = {
		{"envCube", PortType::TextureCube},
		{"irradianceArray", PortType::Texture2DArray},
		{"prefilteredArray", PortType::Texture2DArray},
		{"brdfLut", PortType::Texture2D},
		{"environmentParams", PortType::Vec4},
		{"albedo", PortType::Vec3},
		{"metallic", PortType::Float},
		{"roughness", PortType::Float},
		{"f0", PortType::Vec3},
		{"shadingNormal", PortType::Vec3},
		{"geometricNormal", PortType::Vec3},
		{"viewDir", PortType::Vec3},
	};
	def.outputs = {
		{"ambientRadiance", PortType::Vec3},
		{"specularShare", PortType::Float},
	};
	Builder b{def.nodes, def.links};
	const std::uint32_t in = b.add(NodeKind::GroupInput);
	const std::uint32_t out = b.add(NodeKind::GroupOutput);

	const Ref envCube{in, 0};
	const Ref irrArr{in, 1};
	const Ref prefArr{in, 2};
	const Ref brdfLut{in, 3};
	const Ref envP = b.sep4(Ref{in, 4});
	const Ref envMode = envP;
	const Ref envInt{envP.node, 1};
	const Ref diffMip{envP.node, 2};
	const Ref maxSpecMip{envP.node, 3};
	const Ref albedo{in, 5};
	const Ref metallic{in, 6};
	const Ref roughness{in, 7};
	const Ref f0{in, 8};
	const Ref n{in, 9};
	const Ref geoN{in, 10};
	const Ref v{in, 11};

	const Ref usePref = b.fLt(b.cFloat(1.5f), envMode);
	const Ref nDotV = b.fSat(b.v3Dot(n, v));
	const Ref refl = b.v3Reflect(b.v3Scale(v, b.cFloat(-1.0f)), n);
	const Ref specMip = b.fMul(roughness, maxSpecMip);

	const Ref irrFace = b.groupCall("Lotte.Ibl.CubeFaceUv", {n});
	const Ref irrArrSample = b.sep4(b.call(NodeKind::SampleTexture2DArrayLod,
			{irrArr, irrFace, Ref{irrFace.node, 1}, b.cFloat(0.0f)}));
	const Ref irrRawSample = b.sep4(b.call(NodeKind::SampleCubeLod, {envCube, n, diffMip}));
	const Ref diffIrr = b.v3Sel(usePref,
			b.v3(irrArrSample, Ref{irrArrSample.node, 1}, Ref{irrArrSample.node, 2}),
			b.v3(irrRawSample, Ref{irrRawSample.node, 1}, Ref{irrRawSample.node, 2}));

	const Ref prefFace = b.groupCall("Lotte.Ibl.CubeFaceUv", {refl});
	const Ref prefArrSample = b.sep4(b.call(NodeKind::SampleTexture2DArrayLod,
			{prefArr, prefFace, Ref{prefFace.node, 1}, specMip}));
	const Ref prefRawSample = b.sep4(b.call(NodeKind::SampleCubeLod, {envCube, refl, specMip}));
	const Ref prefiltered = b.v3Sel(usePref,
			b.v3(prefArrSample, Ref{prefArrSample.node, 1}, Ref{prefArrSample.node, 2}),
			b.v3(prefRawSample, Ref{prefRawSample.node, 1}, Ref{prefRawSample.node, 2}));

	const Ref brdfTex = b.sep4(b.call(NodeKind::TextureSampleLod,
			{brdfLut, b.v2(roughness, nDotV), b.cFloat(0.0f)}));
	const Ref brdfFit = b.sep2(b.groupCall("Lotte.Pbr.IntegrateBrdf", {nDotV, roughness}));
	const Ref brdfX = b.fSel(usePref, brdfTex, brdfFit);
	const Ref brdfY = b.fSel(usePref, Ref{brdfTex.node, 1}, Ref{brdfFit.node, 1});
	const Ref ms = b.groupCall("Lotte.Pbr.SpecularMultiscatter", {f0, b.v2(brdfX, brdfY)});
	const Ref hFade = b.groupCall("Lotte.Pbr.HorizonFade", {refl, geoN});

	const Ref diffIbl = b.v3Scale(b.v3Mul(albedo, diffIrr),
			b.fMul(b.fOneMinus(metallic), envInt));
	const Ref specTint = b.v3Add(b.v3Scale(f0, brdfX), b.v3(brdfY, brdfY, brdfY));
	const Ref specIbl = b.v3Scale(b.v3Mul(b.v3Mul(prefiltered, specTint), ms),
			b.fMul(envInt, hFade));
	const Ref total = b.v3Add(diffIbl, specIbl);

	const Ref diffS = b.sep3(diffIbl);
	const Ref specS = b.sep3(specIbl);
	const Ref diffLum = b.call(NodeKind::Luminance,
			{b.v4(diffS, Ref{diffS.node, 1}, Ref{diffS.node, 2}, b.cFloat(1.0f))});
	const Ref specLum = b.call(NodeKind::Luminance,
			{b.v4(specS, Ref{specS.node, 1}, Ref{specS.node, 2}, b.cFloat(1.0f))});
	const Ref share = b.fDiv(specLum, b.fMax(b.fAdd(diffLum, specLum), b.cFloat(1e-5f)));

	b.wire(total, out, 0);
	b.wire(share, out, 1);
	return def;
}

CompositeNodeDef punctualLightStepGroup()
{
	CompositeNodeDef def;
	def.name = "Lotte.Lighting.PunctualLightStep";
	def.inputs = {
		{"iterIndex", PortType::Float},
		{"accumRadiance", PortType::Vec4},
		{"lightsBuffer", PortType::StorageBuffer},
		{"clusterIndicesBuffer", PortType::StorageBuffer},
		{"clusterBaseOffset", PortType::Float},
		{"worldPos", PortType::Vec3},
		{"normal", PortType::Vec3},
		{"viewDir", PortType::Vec3},
		{"albedo", PortType::Vec3},
		{"f0", PortType::Vec3},
		{"metalRoughAlpha", PortType::Vec3},
		{"punctualCount", PortType::Float},
		{"directMultiscatter", PortType::Vec3},
		{"nDotV", PortType::Float},
	};
	def.outputs = {{"nextRadiance", PortType::Vec4}};
	Builder b{def.nodes, def.links};
	const std::uint32_t in = b.add(NodeKind::GroupInput);
	const std::uint32_t out = b.add(NodeKind::GroupOutput);

	const Ref iterIdx{in, 0};
	const Ref accum = b.sep4(Ref{in, 1});
	const Ref lightsBuf{in, 2};
	const Ref indicesBuf{in, 3};
	const Ref baseOffset{in, 4};
	const Ref worldPos{in, 5};
	const Ref n{in, 6};
	const Ref v{in, 7};
	const Ref albedo{in, 8};
	const Ref f0{in, 9};
	const Ref mra = b.sep3(Ref{in, 10});
	const Ref metallic = mra;
	const Ref alpha{mra.node, 2};
	const Ref punctualCount{in, 11};
	const Ref ms{in, 12};
	const Ref nDotV{in, 13};

	const Ref lightIdx = b.call(NodeKind::StorageBufferLoadUint,
			{indicesBuf, b.fAdd(baseOffset, iterIdx)});
	const Ref validLight = b.fLt(lightIdx, punctualCount);
	const Ref base = b.fMul(lightIdx, b.cFloat(4.0f));
	const Ref posRange = b.sep4(b.call(NodeKind::StorageBufferLoadVec4, {lightsBuf, base}));
	const Ref colRange = b.sep4(b.call(NodeKind::StorageBufferLoadVec4,
			{lightsBuf, b.fAdd(base, b.cFloat(1.0f))}));
	const Ref dirKind = b.sep4(b.call(NodeKind::StorageBufferLoadVec4,
			{lightsBuf, b.fAdd(base, b.cFloat(2.0f))}));
	const Ref cone = b.sep4(b.call(NodeKind::StorageBufferLoadVec4,
			{lightsBuf, b.fAdd(base, b.cFloat(3.0f))}));

	const Ref lightPos = b.v3(posRange, Ref{posRange.node, 1}, Ref{posRange.node, 2});
	const Ref intensity = Ref{posRange.node, 3};
	const Ref lightCol = b.v3(colRange, Ref{colRange.node, 1}, Ref{colRange.node, 2});
	const Ref range = Ref{colRange.node, 3};
	const Ref spotDir = b.v3NormalizeOr(
			b.v3(dirKind, Ref{dirKind.node, 1}, Ref{dirKind.node, 2}),
			b.cVec3(0.0f, -1.0f, 0.0f));
	const Ref isSpot = b.fLt(b.cFloat(0.5f), Ref{dirKind.node, 3});

	const Ref toLight = b.v3Sub(lightPos, worldPos);
	const Ref distSq = b.v3Dot(toLight, toLight);
	const Ref safeDistSq = b.fMax(distSq, b.cFloat(1e-4f));
	const Ref invDist = b.fRsqrt(safeDistSq);
	const Ref l = b.v3Scale(toLight, invDist);
	const Ref dist = b.fSqrt(safeDistSq);

	const Ref hasRange = b.fLt(b.cFloat(0.0f), range);
	const Ref ratio = b.fDiv(dist, b.fMax(range, b.cFloat(1e-4f)));
	const Ref r2 = b.fMul(ratio, ratio);
	const Ref win = b.fSat(b.fOneMinus(b.fMul(r2, r2)));
	const Ref rangeAtten = b.fSel(hasRange, b.fMul(win, win), b.cFloat(1.0f));

	const Ref cosAng = b.v3Dot(b.v3Scale(l, b.cFloat(-1.0f)), spotDir);
	const Ref coneDenom = b.fMax(b.fSub(cone, Ref{cone.node, 1}), b.cFloat(1e-4f));
	const Ref spotLin = b.fSat(b.fDiv(b.fSub(cosAng, Ref{cone.node, 1}), coneDenom));
	const Ref spotSmooth = b.fMul(b.fMul(spotLin, spotLin),
			b.fSub(b.cFloat(3.0f), b.fMul(b.cFloat(2.0f), spotLin)));
	const Ref spotAtten = b.fSel(isSpot, spotSmooth, b.cFloat(1.0f));

	const Ref atten = b.fMul(b.fDiv(b.fMul(b.fMul(intensity, rangeAtten), spotAtten), safeDistSq),
			validLight);
	const Ref nDotL = b.fSat(b.v3Dot(n, l));
	const Ref h = b.v3NormalizeOr(b.v3Add(v, l), n);
	const Ref nDotH = b.fSat(b.v3Dot(n, h));
	const Ref vDotH = b.fSat(b.v3Dot(v, h));

	const Ref d = b.groupCall("Lotte.Pbr.DistributionGgx", {nDotH, alpha});
	const Ref vis = b.groupCall("Lotte.Pbr.VisibilitySmithGgx", {nDotV, nDotL, alpha});
	const Ref fres = b.groupCall("Lotte.Pbr.FresnelSchlickRgb", {vDotH, f0});

	const Ref spec = b.v3Mul(b.v3Scale(fres, b.fMul(d, vis)), ms);
	const Ref diff = b.v3Scale(b.v3Mul(b.v3Sub(b.cVec3(1.0f, 1.0f, 1.0f), fres), albedo),
			b.fMul(b.fOneMinus(metallic), b.cFloat(kPiInverse)));
	const Ref contrib = b.v3Mul(b.v3Add(diff, spec),
			b.v3Scale(lightCol, b.fMul(nDotL, atten)));

	const Ref prevRgb = b.v3(accum, Ref{accum.node, 1}, Ref{accum.node, 2});
	const Ref nextRgb = b.v3Add(prevRgb, contrib);
	const Ref ns = b.sep3(nextRgb);
	b.wire(b.v4(ns, Ref{ns.node, 1}, Ref{ns.node, 2}, b.cFloat(1.0f)), out, 0);
	return def;
}

CompositeNodeDef clusteredPunctualGroup()
{
	CompositeNodeDef def;
	def.name = "Lotte.Lighting.ClusteredPunctual";
	def.inputs = {
		{"lightsBuffer", PortType::StorageBuffer},
		{"clusterCountsBuffer", PortType::StorageBuffer},
		{"clusterIndicesBuffer", PortType::StorageBuffer},
		{"pixelCoord", PortType::Vec2},
		{"depth", PortType::Float},
		{"viewportDims", PortType::Vec2},
		{"clusterGridDims", PortType::Vec3},
		{"clusterParams", PortType::Vec4}, // x near, y far, z maxPerCluster, w punctualCount
		{"worldPos", PortType::Vec3},
		{"normal", PortType::Vec3},
		{"viewDir", PortType::Vec3},
		{"albedo", PortType::Vec3},
		{"f0", PortType::Vec3},
		{"metalRough", PortType::Vec2},
	};
	def.outputs = {{"radiance", PortType::Vec3}};
	Builder b{def.nodes, def.links};
	const std::uint32_t in = b.add(NodeKind::GroupInput);
	const std::uint32_t out = b.add(NodeKind::GroupOutput);

	const Ref px = b.sep2(Ref{in, 3});
	const Ref depth{in, 4};
	const Ref vp = b.sep2(Ref{in, 5});
	const Ref grid = b.sep3(Ref{in, 6});
	const Ref cp = b.sep4(Ref{in, 7});
	const Ref nearP = cp;
	const Ref farP{cp.node, 1};
	const Ref maxPerCluster{cp.node, 2};
	const Ref punctualCount{cp.node, 3};

	const Ref vpX = vp;
	const Ref vpY{vp.node, 1};
	const Ref vpH = b.fAbs(vpY);
	const Ref flipY = b.fLt(vpY, b.cFloat(0.0f));
	const Ref fragY = b.fSel(flipY, b.fSub(vpH, Ref{px.node, 1}), Ref{px.node, 1});
	const Ref cx = b.fClamp(b.fFloor(b.fMul(b.fDiv(px, b.fMax(vpX, b.cFloat(1.0f))), grid)),
			b.cFloat(0.0f), b.fSub(grid, b.cFloat(1.0f)));
	const Ref cy = b.fClamp(b.fFloor(b.fMul(
			b.fDiv(fragY, b.fMax(vpH, b.cFloat(1.0f))), Ref{grid.node, 1})),
			b.cFloat(0.0f), b.fSub(Ref{grid.node, 1}, b.cFloat(1.0f)));
	const Ref denomDepth = b.fMax(b.fSub(farP, b.fMul(b.fSat(depth), b.fSub(farP, nearP))),
			b.cFloat(1e-6f));
	const Ref viewDepth = b.fClamp(b.fDiv(b.fMul(nearP, farP), denomDepth), nearP, farP);
	const Ref logRatio = b.fMax(b.fLog(b.fDiv(farP, b.fMax(nearP, b.cFloat(1e-6f)))),
			b.cFloat(1e-6f));
	const Ref sliceFrac = b.fSat(b.fDiv(b.fLog(b.fDiv(viewDepth, b.fMax(nearP, b.cFloat(1e-6f)))),
			logRatio));
	const Ref cz = b.fClamp(b.fFloor(b.fMul(sliceFrac, Ref{grid.node, 2})),
			b.cFloat(0.0f), b.fSub(Ref{grid.node, 2}, b.cFloat(1.0f)));
	const Ref cell = b.fAdd(b.fMul(b.fAdd(b.fMul(cz, Ref{grid.node, 1}), cy), grid), cx);

	const Ref count = b.fMin(b.call(NodeKind::StorageBufferLoadUint, {Ref{in, 1}, cell}),
			maxPerCluster);
	const Ref baseOffset = b.fMul(cell, maxPerCluster);

	// Hoist loop-invariant GGX alpha, N.V and multiscatter compensation outside the loop.
	const Ref mr = b.sep2(Ref{in, 13});
	const Ref metallic = mr;
	const Ref roughness{mr.node, 1};
	const Ref alpha = b.groupCall("Lotte.Pbr.GgxAlpha", {roughness});
	const Ref nDotV = b.fSat(b.v3Dot(Ref{in, 9}, Ref{in, 10}));
	const Ref brdf = b.groupCall("Lotte.Pbr.IntegrateBrdf", {nDotV, roughness});
	const Ref ms = b.groupCall("Lotte.Pbr.SpecularMultiscatter", {Ref{in, 12}, brdf});

	const std::uint32_t loopId = b.add(NodeKind::RepeatLoop, {32.0f},
			"Lotte.Lighting.PunctualLightStep");
	b.wire(count, loopId, 0);
	b.wire(b.cVec4(0.0f, 0.0f, 0.0f, 0.0f), loopId, 1);
	b.wire(Ref{in, 0}, loopId, 2);
	b.wire(Ref{in, 2}, loopId, 3);
	b.wire(baseOffset, loopId, 4);
	b.wire(Ref{in, 8}, loopId, 5);
	b.wire(Ref{in, 9}, loopId, 6);
	b.wire(Ref{in, 10}, loopId, 7);
	b.wire(Ref{in, 11}, loopId, 8);
	b.wire(Ref{in, 12}, loopId, 9);
	b.wire(b.v3(metallic, roughness, alpha), loopId, 10);
	b.wire(punctualCount, loopId, 11);
	b.wire(ms, loopId, 12);
	b.wire(nDotV, loopId, 13);

	const Ref ls = b.sep4(Ref{loopId, 0});
	b.wire(b.v3(ls, Ref{ls.node, 1}, Ref{ls.node, 2}), out, 0);
	return def;
}

CompositeNodeDef rectAreaLightGroup()
{
	CompositeNodeDef def;
	def.name = "Lotte.Lighting.RectAreaLight";
	def.inputs = {
		{"worldPos", PortType::Vec3},
		{"normal", PortType::Vec3},
		{"viewDir", PortType::Vec3},
		{"albedo", PortType::Vec3},
		{"f0", PortType::Vec3},
		{"metalRough", PortType::Vec2},
		{"areaPosWidth", PortType::Vec4},
		{"areaRightHeight", PortType::Vec4},
		{"areaUp", PortType::Vec4},
		{"areaColour", PortType::Vec4},
	};
	def.outputs = {{"radiance", PortType::Vec3}};
	Builder b{def.nodes, def.links};
	const std::uint32_t in = b.add(NodeKind::GroupInput);
	const std::uint32_t out = b.add(NodeKind::GroupOutput);

	const Ref worldPos{in, 0};
	const Ref n{in, 1};
	const Ref v{in, 2};
	const Ref albedo{in, 3};
	const Ref f0{in, 4};
	const Ref mr = b.sep2(Ref{in, 5});
	const Ref metallic = mr;
	const Ref roughness{mr.node, 1};

	const Ref pw = b.sep4(Ref{in, 6});
	const Ref centre = b.v3(pw, Ref{pw.node, 1}, Ref{pw.node, 2});
	const Ref halfW = b.fMul(Ref{pw.node, 3}, b.cFloat(0.5f));
	const Ref rh = b.sep4(Ref{in, 7});
	const Ref right = b.v3NormalizeOr(
			b.v3(rh, Ref{rh.node, 1}, Ref{rh.node, 2}), b.cVec3(1.0f, 0.0f, 0.0f));
	const Ref halfH = b.fMul(Ref{rh.node, 3}, b.cFloat(0.5f));
	const Ref upS = b.sep4(Ref{in, 8});
	const Ref up = b.v3NormalizeOr(
			b.v3(upS, Ref{upS.node, 1}, Ref{upS.node, 2}), b.cVec3(0.0f, 0.0f, 1.0f));
	const Ref colS = b.sep4(Ref{in, 9});
	const Ref colour = b.v3(colS, Ref{colS.node, 1}, Ref{colS.node, 2});

	const Ref offset = b.v3Sub(worldPos, centre);
	const Ref s = b.fClamp(b.v3Dot(offset, right), b.fNeg(halfW), halfW);
	const Ref t = b.fClamp(b.v3Dot(offset, up), b.fNeg(halfH), halfH);
	const Ref closest = b.v3Add(centre, b.v3Add(b.v3Scale(right, s), b.v3Scale(up, t)));
	const Ref toLight = b.v3Sub(closest, worldPos);
	const Ref areaDist = b.v3Len(toLight);
	const Ref areaDir = b.v3Scale(toLight, b.fDiv(b.cFloat(1.0f), b.fMax(areaDist, b.cFloat(1e-6f))));
	const Ref areaNdotL = b.fSat(b.v3Dot(n, areaDir));

	// Four CCW corners matching `lambert_core.frag.hlsl::areaLight`.
	const Ref rOff = b.v3Scale(right, halfW);
	const Ref uOff = b.v3Scale(up, halfH);
	const Ref d0 = b.v3Sub(b.v3Sub(b.v3Sub(centre, rOff), uOff), worldPos);
	const Ref d1 = b.v3Sub(b.v3Sub(b.v3Add(centre, rOff), uOff), worldPos);
	const Ref d2 = b.v3Sub(b.v3Add(b.v3Add(centre, rOff), uOff), worldPos);
	const Ref d3 = b.v3Sub(b.v3Add(b.v3Sub(centre, rOff), uOff), worldPos);

	const Ref maxFront = b.fMax(b.fMax(b.v3Dot(n, d0), b.v3Dot(n, d1)),
			b.fMax(b.v3Dot(n, d2), b.v3Dot(n, d3)));
	const Ref isFront = b.fOneMinus(b.fLt(maxFront, b.cFloat(0.0f)));

	const auto edgeAngle = [&](Ref a, Ref c) {
		const Ref denom = b.fMax(b.fMul(b.v3Len(a), b.v3Len(c)), b.cFloat(1e-6f));
		return b.fAcos(b.fClamp(b.fDiv(b.v3Dot(a, c), denom), b.cFloat(-1.0f), b.cFloat(1.0f)));
	};
	const Ref solidAngle = b.fAbs(b.fAdd(
			b.fAdd(edgeAngle(d0, d1), edgeAngle(d1, d2)),
			b.fAdd(edgeAngle(d2, d3), edgeAngle(d3, d0))));

	const Ref valid = b.fMul(b.fMul(isFront, b.fLt(b.cFloat(1e-6f), areaDist)),
			b.fLt(b.cFloat(1e-6f), solidAngle));

	const Ref areaDiff = b.v3Scale(albedo,
			b.fMul(b.fMul(b.fOneMinus(metallic), b.cFloat(kPiInverse)),
					b.fMul(areaNdotL, solidAngle)));

	// Representative-point GGX specular scaled by solid angle.
	const Ref nDotV = b.fSat(b.v3Dot(n, v));
	const Ref h = b.v3NormalizeOr(b.v3Add(v, areaDir), n);
	const Ref nDotH = b.fSat(b.v3Dot(n, h));
	const Ref vDotH = b.fSat(b.v3Dot(v, h));
	const Ref alpha = b.groupCall("Lotte.Pbr.GgxAlpha", {roughness});
	const Ref d = b.groupCall("Lotte.Pbr.DistributionGgx", {nDotH, alpha});
	const Ref vis = b.groupCall("Lotte.Pbr.VisibilitySmithGgx", {nDotV, areaNdotL, alpha});
	const Ref fres = b.groupCall("Lotte.Pbr.FresnelSchlickRgb", {vDotH, f0});
	const Ref areaSpec = b.v3Scale(fres,
			b.fMul(b.fMul(d, vis), b.fMul(b.fMul(areaNdotL, solidAngle), b.cFloat(kPiInverse))));

	b.wire(b.v3Scale(b.v3Mul(b.v3Add(areaDiff, areaSpec), colour), valid), out, 0);
	return def;
}

// --- Standard math, colour, procedural and vector shader node groups ---

CompositeNodeDef mapRangeGroup()
{
	CompositeNodeDef def;
	def.name = "Shader.Math.MapRange";
	def.inputs = {
		{"value", PortType::Float},
		{"fromMin", PortType::Float},
		{"fromMax", PortType::Float},
		{"toMin", PortType::Float},
		{"toMax", PortType::Float},
		{"clamp", PortType::Float},
	};
	def.outputs = {{"result", PortType::Float}};
	Builder b{def.nodes, def.links};
	const std::uint32_t in = b.add(NodeKind::GroupInput);
	const std::uint32_t out = b.add(NodeKind::GroupOutput);
	const Ref span = b.fSub(Ref{in, 2}, Ref{in, 1});
	const Ref safeSpan = b.fSel(b.fLt(b.fAbs(span), b.cFloat(1e-6f)), b.cFloat(1.0f), span);
	const Ref tRaw = b.fDiv(b.fSub(Ref{in, 0}, Ref{in, 1}), safeSpan);
	const Ref t = b.fSel(Ref{in, 5}, b.fSat(tRaw), tRaw);
	b.wire(b.fMix(Ref{in, 3}, Ref{in, 4}, t), out, 0);
	return def;
}

CompositeNodeDef invertColorGroup()
{
	CompositeNodeDef def;
	def.name = "Shader.Color.Invert";
	def.inputs = {{"colour", PortType::Colour}, {"factor", PortType::Float}};
	def.outputs = {{"result", PortType::Colour}};
	Builder b{def.nodes, def.links};
	const std::uint32_t in = b.add(NodeKind::GroupInput);
	const std::uint32_t out = b.add(NodeKind::GroupOutput);
	const Ref c = b.sep4(Ref{in, 0});
	const Ref inv = b.v4(b.fOneMinus(c), b.fOneMinus(Ref{c.node, 1}),
			b.fOneMinus(Ref{c.node, 2}), Ref{c.node, 3});
	b.wire(b.call(NodeKind::Mix, {Ref{in, 0}, inv, Ref{in, 1}}), out, 0);
	return def;
}

CompositeNodeDef brightContrastGroup()
{
	CompositeNodeDef def;
	def.name = "Shader.Color.BrightContrast";
	def.inputs = {
		{"colour", PortType::Colour},
		{"bright", PortType::Float},
		{"contrast", PortType::Float},
	};
	def.outputs = {{"result", PortType::Colour}};
	Builder b{def.nodes, def.links};
	const std::uint32_t in = b.add(NodeKind::GroupInput);
	const std::uint32_t out = b.add(NodeKind::GroupOutput);
	const Ref c = b.sep4(Ref{in, 0});
	const Ref slope = b.fAdd(b.cFloat(1.0f), Ref{in, 2});
	const auto adj = [&](Ref ch) {
		return b.fMax(b.fAdd(b.fMul(b.fSub(ch, b.cFloat(0.5f)), slope),
				b.fAdd(b.cFloat(0.5f), Ref{in, 1})), b.cFloat(0.0f));
	};
	b.wire(b.v4(adj(c), adj(Ref{c.node, 1}), adj(Ref{c.node, 2}), Ref{c.node, 3}), out, 0);
	return def;
}

CompositeNodeDef gammaGroup()
{
	CompositeNodeDef def;
	def.name = "Shader.Color.Gamma";
	def.inputs = {{"colour", PortType::Colour}, {"gamma", PortType::Float}};
	def.outputs = {{"result", PortType::Colour}};
	Builder b{def.nodes, def.links};
	const std::uint32_t in = b.add(NodeKind::GroupInput);
	const std::uint32_t out = b.add(NodeKind::GroupOutput);
	const Ref c = b.sep4(Ref{in, 0});
	const Ref g = b.fMax(Ref{in, 1}, b.cFloat(1e-4f));
	b.wire(b.v4(b.fPow(b.fMax(c, b.cFloat(0.0f)), g),
			b.fPow(b.fMax(Ref{c.node, 1}, b.cFloat(0.0f)), g),
			b.fPow(b.fMax(Ref{c.node, 2}, b.cFloat(0.0f)), g), Ref{c.node, 3}), out, 0);
	return def;
}

CompositeNodeDef rgbToHsvGroup()
{
	CompositeNodeDef def;
	def.name = "Shader.Color.RgbToHsv";
	def.inputs = {{"rgb", PortType::Vec3}};
	def.outputs = {{"hsv", PortType::Vec3}};
	Builder b{def.nodes, def.links};
	const std::uint32_t in = b.add(NodeKind::GroupInput);
	const std::uint32_t out = b.add(NodeKind::GroupOutput);
	const Ref c = b.sep3(Ref{in, 0});
	const Ref r = c;
	const Ref g{c.node, 1};
	const Ref bl{c.node, 2};
	const Ref maxC = b.fMax(r, b.fMax(g, bl));
	const Ref minC = b.fMin(r, b.fMin(g, bl));
	const Ref delta = b.fSub(maxC, minC);
	const Ref safeD = b.fMax(delta, b.cFloat(1e-6f));
	const Ref hR = b.fMod(b.fDiv(b.fSub(g, bl), safeD), b.cFloat(6.0f));
	const Ref hG = b.fAdd(b.fDiv(b.fSub(bl, r), safeD), b.cFloat(2.0f));
	const Ref hB = b.fAdd(b.fDiv(b.fSub(r, g), safeD), b.cFloat(4.0f));
	const Ref rMax = b.fOneMinus(b.fLt(r, maxC));
	const Ref gMax = b.fOneMinus(b.fLt(g, maxC));
	const Ref hRaw = b.fSel(rMax, hR, b.fSel(gMax, hG, hB));
	const Ref h = b.fSel(b.fLt(delta, b.cFloat(1e-6f)), b.cFloat(0.0f),
			b.fFract(b.fDiv(hRaw, b.cFloat(6.0f))));
	const Ref s = b.fSel(b.fLt(maxC, b.cFloat(1e-6f)), b.cFloat(0.0f),
			b.fDiv(delta, b.fMax(maxC, b.cFloat(1e-6f))));
	b.wire(b.v3(h, s, maxC), out, 0);
	return def;
}

CompositeNodeDef hsvToRgbGroup()
{
	CompositeNodeDef def;
	def.name = "Shader.Color.HsvToRgb";
	def.inputs = {{"hsv", PortType::Vec3}};
	def.outputs = {{"rgb", PortType::Vec3}};
	Builder b{def.nodes, def.links};
	const std::uint32_t in = b.add(NodeKind::GroupInput);
	const std::uint32_t out = b.add(NodeKind::GroupOutput);
	const Ref hsv = b.sep3(Ref{in, 0});
	const Ref h6 = b.fMul(b.fFract(hsv), b.cFloat(6.0f));
	const Ref s{hsv.node, 1};
	const Ref v{hsv.node, 2};
	const auto ch = [&](float k) {
		const Ref p = b.fSat(b.fSub(b.fAbs(b.fSub(b.fMod(b.fAdd(h6, b.cFloat(k)),
				b.cFloat(6.0f)), b.cFloat(3.0f))), b.cFloat(1.0f)));
		return b.fMul(v, b.fMix(b.cFloat(1.0f), p, s));
	};
	b.wire(b.v3(ch(0.0f), ch(4.0f), ch(2.0f)), out, 0);
	return def;
}

CompositeNodeDef hueSaturationValueGroup()
{
	CompositeNodeDef def;
	def.name = "Shader.Color.HueSaturationValue";
	def.inputs = {
		{"colour", PortType::Colour},
		{"hueShift", PortType::Float},
		{"saturation", PortType::Float},
		{"value", PortType::Float},
		{"factor", PortType::Float},
	};
	def.outputs = {{"result", PortType::Colour}};
	Builder b{def.nodes, def.links};
	const std::uint32_t in = b.add(NodeKind::GroupInput);
	const std::uint32_t out = b.add(NodeKind::GroupOutput);
	const Ref c = b.sep4(Ref{in, 0});
	const Ref rgb = b.v3(c, Ref{c.node, 1}, Ref{c.node, 2});
	const Ref hsv = b.sep3(b.groupCall("Shader.Color.RgbToHsv", {rgb}));
	const Ref h = b.fFract(b.fAdd(hsv, Ref{in, 1}));
	const Ref s = b.fSat(b.fMul(Ref{hsv.node, 1}, Ref{in, 2}));
	const Ref v = b.fMax(b.fMul(Ref{hsv.node, 2}, Ref{in, 3}), b.cFloat(0.0f));
	const Ref outRgb = b.sep3(b.groupCall("Shader.Color.HsvToRgb", {b.v3(h, s, v)}));
	const Ref adjusted = b.v4(outRgb, Ref{outRgb.node, 1}, Ref{outRgb.node, 2}, Ref{c.node, 3});
	b.wire(b.call(NodeKind::Mix, {Ref{in, 0}, adjusted, Ref{in, 4}}), out, 0);
	return def;
}

CompositeNodeDef colorRamp3Group()
{
	CompositeNodeDef def;
	def.name = "Shader.Color.Ramp3";
	def.inputs = {
		{"factor", PortType::Float},
		{"posMid", PortType::Float},
		{"colour0", PortType::Colour},
		{"colourMid", PortType::Colour},
		{"colour1", PortType::Colour},
	};
	def.outputs = {{"result", PortType::Colour}};
	Builder b{def.nodes, def.links};
	const std::uint32_t in = b.add(NodeKind::GroupInput);
	const std::uint32_t out = b.add(NodeKind::GroupOutput);
	const Ref f = b.fSat(Ref{in, 0});
	const Ref mid = b.fClamp(Ref{in, 1}, b.cFloat(1e-4f), b.cFloat(1.0f - 1e-4f));
	const Ref t0 = b.fSat(b.fDiv(f, mid));
	const Ref t1 = b.fSat(b.fDiv(b.fSub(f, mid), b.fOneMinus(mid)));
	const Ref low = b.call(NodeKind::Mix, {Ref{in, 2}, Ref{in, 3}, t0});
	const Ref high = b.call(NodeKind::Mix, {Ref{in, 3}, Ref{in, 4}, t1});
	b.wire(b.call(NodeKind::Vec4Select, {b.fLt(f, mid), low, high}), out, 0);
	return def;
}

CompositeNodeDef layerWeightGroup()
{
	CompositeNodeDef def;
	def.name = "Shader.Input.LayerWeight";
	def.inputs = {
		{"blend", PortType::Float},
		{"normal", PortType::Vec3},
		{"viewDir", PortType::Vec3},
	};
	def.outputs = {{"fresnel", PortType::Float}, {"facing", PortType::Float}};
	Builder b{def.nodes, def.links};
	const std::uint32_t in = b.add(NodeKind::GroupInput);
	const std::uint32_t out = b.add(NodeKind::GroupOutput);
	const Ref blend = b.fClamp(Ref{in, 0}, b.cFloat(0.0f), b.cFloat(0.999f));
	const Ref nDotV = b.fSat(b.fAbs(b.v3Dot(Ref{in, 1}, Ref{in, 2})));
	const Ref ior = b.fDiv(b.cFloat(1.0f), b.fMax(b.fOneMinus(blend), b.cFloat(1e-4f)));
	const Ref fresnel = b.call(NodeKind::Fresnel, {Ref{in, 1}, Ref{in, 2}, ior});
	const Ref facing = b.fOneMinus(b.fPow(nDotV, b.fAdd(b.cFloat(1.0f),
			b.fMul(blend, b.cFloat(4.0f)))));
	b.wire(fresnel, out, 0);
	b.wire(facing, out, 1);
	return def;
}

CompositeNodeDef gradientTextureGroup()
{
	CompositeNodeDef def;
	def.name = "Shader.Texture.Gradient";
	def.inputs = {{"uv", PortType::Vec2}};
	def.outputs = {{"factor", PortType::Float}};
	Builder b{def.nodes, def.links};
	const std::uint32_t in = b.add(NodeKind::GroupInput);
	const std::uint32_t out = b.add(NodeKind::GroupOutput);
	b.wire(b.fSat(b.sep2(Ref{in, 0})), out, 0);
	return def;
}

CompositeNodeDef waveTextureGroup()
{
	CompositeNodeDef def;
	def.name = "Shader.Texture.Wave";
	def.inputs = {
		{"uv", PortType::Vec2},
		{"scale", PortType::Float},
		{"distortion", PortType::Float},
		{"phase", PortType::Float},
	};
	def.outputs = {{"factor", PortType::Float}};
	Builder b{def.nodes, def.links};
	const std::uint32_t in = b.add(NodeKind::GroupInput);
	const std::uint32_t out = b.add(NodeKind::GroupOutput);
	const Ref u = b.sep2(Ref{in, 0});
	const Ref coord = b.fMul(b.fAdd(u, Ref{u.node, 1}), Ref{in, 1});
	const Ref noise = b.call(NodeKind::ValueNoise2D, {Ref{in, 0}, b.fMul(Ref{in, 1}, b.cFloat(2.0f))});
	const Ref arg = b.fAdd(b.fAdd(coord, b.fMul(noise, Ref{in, 2})), Ref{in, 3});
	b.wire(b.fAdd(b.fMul(b.fSin(arg), b.cFloat(0.5f)), b.cFloat(0.5f)), out, 0);
	return def;
}

CompositeNodeDef brickTextureGroup()
{
	CompositeNodeDef def;
	def.name = "Shader.Texture.Brick";
	def.inputs = {
		{"uv", PortType::Vec2},
		{"scale", PortType::Float},
		{"mortarSize", PortType::Float},
		{"brickColour", PortType::Colour},
		{"mortarColour", PortType::Colour},
	};
	def.outputs = {{"colour", PortType::Colour}, {"mortarMask", PortType::Float}};
	Builder b{def.nodes, def.links};
	const std::uint32_t in = b.add(NodeKind::GroupInput);
	const std::uint32_t out = b.add(NodeKind::GroupOutput);
	const Ref u = b.sep2(Ref{in, 0});
	const Ref x = b.fMul(u, Ref{in, 1});
	const Ref y = b.fMul(Ref{u.node, 1}, Ref{in, 1});
	const Ref row = b.fFloor(y);
	const Ref stagger = b.fMul(b.fMod(row, b.cFloat(2.0f)), b.cFloat(0.5f));
	const Ref fx = b.fFract(b.fAdd(x, stagger));
	const Ref fy = b.fFract(y);
	const Ref ms = b.fClamp(Ref{in, 2}, b.cFloat(0.0f), b.cFloat(0.45f));
	const Ref bx = b.fMul(b.fOneMinus(b.fLt(fx, ms)), b.fLt(fx, b.fOneMinus(ms)));
	const Ref by = b.fMul(b.fOneMinus(b.fLt(fy, ms)), b.fLt(fy, b.fOneMinus(ms)));
	const Ref brick = b.fMul(bx, by);
	const Ref mortar = b.fOneMinus(brick);
	b.wire(b.call(NodeKind::Mix, {Ref{in, 3}, Ref{in, 4}, mortar}), out, 0);
	b.wire(mortar, out, 1);
	return def;
}

CompositeNodeDef bumpGroup()
{
	CompositeNodeDef def;
	def.name = "Shader.Vector.Bump";
	def.inputs = {
		{"height", PortType::Float},
		{"worldPos", PortType::Vec3},
		{"normal", PortType::Vec3},
		{"strength", PortType::Float},
		{"distance", PortType::Float},
	};
	def.outputs = {{"normal", PortType::Vec3}};
	Builder b{def.nodes, def.links};
	const std::uint32_t in = b.add(NodeKind::GroupInput);
	const std::uint32_t out = b.add(NodeKind::GroupOutput);
	const Ref n = b.v3NormalizeOr(Ref{in, 2}, b.cVec3(0.0f, 1.0f, 0.0f));
	const Ref dpX = b.ddx3(Ref{in, 1});
	const Ref dpY = b.ddy3(Ref{in, 1});
	const Ref r1 = b.v3Cross(dpY, n);
	const Ref r2 = b.v3Cross(n, dpX);
	const Ref det = b.v3Dot(dpX, r1);
	const Ref surfGrad = b.v3Add(b.v3Scale(r1, b.ddxF(Ref{in, 0})),
			b.v3Scale(r2, b.ddyF(Ref{in, 0})));
	const Ref signDet = b.fSel(b.fLt(det, b.cFloat(0.0f)), b.cFloat(-1.0f), b.cFloat(1.0f));
	const Ref bumped = b.v3NormalizeOr(
			b.v3Sub(b.v3Scale(n, b.fAbs(det)),
					b.v3Scale(surfGrad, b.fMul(signDet, Ref{in, 4}))),
			n);
	b.wire(b.v3NormalizeOr(b.v3Mix(n, bumped, b.fSat(Ref{in, 3})), n), out, 0);
	return def;
}

CompositeNodeDef vectorRotateZGroup()
{
	CompositeNodeDef def;
	def.name = "Shader.Vector.RotateZ";
	def.inputs = {{"vector", PortType::Vec3}, {"angle", PortType::Float}};
	def.outputs = {{"result", PortType::Vec3}};
	Builder b{def.nodes, def.links};
	const std::uint32_t in = b.add(NodeKind::GroupInput);
	const std::uint32_t out = b.add(NodeKind::GroupOutput);
	const Ref s = b.sep3(Ref{in, 0});
	const Ref sn = b.fSin(Ref{in, 1});
	const Ref cs = b.fCos(Ref{in, 1});
	const Ref rx = b.fSub(b.fMul(s, cs), b.fMul(Ref{s.node, 1}, sn));
	const Ref ry = b.fAdd(b.fMul(s, sn), b.fMul(Ref{s.node, 1}, cs));
	b.wire(b.v3(rx, ry, Ref{s.node, 2}), out, 0);
	return def;
}

CompositeNodeDef whiteNoise2dGroup()
{
	CompositeNodeDef def;
	def.name = "Shader.Texture.WhiteNoise2D";
	def.inputs = {{"uv", PortType::Vec2}};
	def.outputs = {{"value", PortType::Float}, {"colour", PortType::Vec3}};
	Builder b{def.nodes, def.links};
	const std::uint32_t in = b.add(NodeKind::GroupInput);
	const std::uint32_t out = b.add(NodeKind::GroupOutput);
	const Ref s = b.sep2(Ref{in, 0});
	const Ref p3 = b.v3(s, Ref{s.node, 1}, b.cFloat(0.0f));
	const auto hash = [&](float kx, float ky, float kz, float mul) {
		return b.fFract(b.fMul(b.fSin(b.v3Dot(p3, b.cVec3(kx, ky, kz))), b.cFloat(mul)));
	};
	const Ref r = hash(12.9898f, 78.233f, 37.719f, 43758.5453f);
	const Ref g = hash(39.3468f, 11.135f, 83.155f, 24634.6345f);
	const Ref bl = hash(73.156f, 52.235f, 9.151f, 31415.9265f);
	b.wire(r, out, 0);
	b.wire(b.v3(r, g, bl), out, 1);
	return def;
}

CompositeNodeDef whiteNoise3dGroup()
{
	CompositeNodeDef def;
	def.name = "Shader.Texture.WhiteNoise3D";
	def.inputs = {{"pos", PortType::Vec3}};
	def.outputs = {{"value", PortType::Float}, {"colour", PortType::Vec3}};
	Builder b{def.nodes, def.links};
	const std::uint32_t in = b.add(NodeKind::GroupInput);
	const std::uint32_t out = b.add(NodeKind::GroupOutput);
	const Ref p3{in, 0};
	const auto hash = [&](float kx, float ky, float kz, float mul) {
		return b.fFract(b.fMul(b.fSin(b.v3Dot(p3, b.cVec3(kx, ky, kz))), b.cFloat(mul)));
	};
	const Ref r = hash(12.9898f, 78.233f, 37.719f, 43758.5453f);
	const Ref g = hash(39.3468f, 11.135f, 83.155f, 24634.6345f);
	const Ref bl = hash(73.156f, 52.235f, 9.151f, 31415.9265f);
	b.wire(r, out, 0);
	b.wire(b.v3(r, g, bl), out, 1);
	return def;
}

CompositeNodeDef fbmNoise2dGroup()
{
	CompositeNodeDef def;
	def.name = "Shader.Texture.FbmNoise2D";
	def.inputs = {
		{"uv", PortType::Vec2},
		{"scale", PortType::Float},
		{"roughness", PortType::Float},
		{"lacunarity", PortType::Float},
	};
	def.outputs = {{"factor", PortType::Float}};
	Builder b{def.nodes, def.links};
	const std::uint32_t in = b.add(NodeKind::GroupInput);
	const std::uint32_t out = b.add(NodeKind::GroupOutput);
	const Ref uv{in, 0};
	Ref freq = b.fMax(Ref{in, 1}, b.cFloat(1e-4f));
	const Ref rough = b.fClamp(Ref{in, 2}, b.cFloat(0.0f), b.cFloat(1.0f));
	const Ref lac = b.fMax(Ref{in, 3}, b.cFloat(1.0f));
	Ref amp = b.cFloat(1.0f);
	Ref sum = b.cFloat(0.0f);
	Ref norm = b.cFloat(0.0f);
	for (int oct = 0; oct < 4; ++oct) {
		const Ref n = b.call(NodeKind::ValueNoise2D, {uv, freq});
		sum = b.fAdd(sum, b.fMul(n, amp));
		norm = b.fAdd(norm, amp);
		freq = b.fMul(freq, lac);
		amp = b.fMul(amp, rough);
	}
	b.wire(b.fDiv(sum, b.fMax(norm, b.cFloat(1e-5f))), out, 0);
	return def;
}

CompositeNodeDef voronoi2dGroup()
{
	CompositeNodeDef def;
	def.name = "Shader.Texture.Voronoi2D";
	def.inputs = {
		{"uv", PortType::Vec2},
		{"scale", PortType::Float},
		{"randomness", PortType::Float},
	};
	def.outputs = {
		{"distance", PortType::Float},
		{"colour", PortType::Vec3},
		{"position", PortType::Vec2},
	};
	Builder b{def.nodes, def.links};
	const std::uint32_t in = b.add(NodeKind::GroupInput);
	const std::uint32_t out = b.add(NodeKind::GroupOutput);
	const Ref uvs = b.sep2(Ref{in, 0});
	const Ref scale = b.fMax(Ref{in, 1}, b.cFloat(1e-4f));
	const Ref rnd = b.fSat(Ref{in, 2});
	const Ref sx = b.fMul(uvs, scale);
	const Ref sy = b.fMul(Ref{uvs.node, 1}, scale);
	const Ref cellX = b.fFloor(sx);
	const Ref cellY = b.fFloor(sy);
	const Ref fracX = b.fSub(sx, cellX);
	const Ref fracY = b.fSub(sy, cellY);

	Ref bestDist = b.cFloat(1e6f);
	Ref bestCol = b.cVec3(0.0f, 0.0f, 0.0f);
	Ref bestPos = b.cVec2(0.0f, 0.0f);
	for (int oy = -1; oy <= 1; ++oy) {
		for (int ox = -1; ox <= 1; ++ox) {
			const Ref nx = b.fAdd(cellX, b.cFloat(static_cast<float>(ox)));
			const Ref ny = b.fAdd(cellY, b.cFloat(static_cast<float>(oy)));
			const Ref hOut = b.groupCall("Shader.Texture.WhiteNoise2D", {b.v2(nx, ny)});
			const Ref hc = b.sep3(Ref{hOut.node, 1});
			const Ref px = b.fAdd(b.cFloat(static_cast<float>(ox)),
					b.fMix(b.cFloat(0.5f), hc, rnd));
			const Ref py = b.fAdd(b.cFloat(static_cast<float>(oy)),
					b.fMix(b.cFloat(0.5f), Ref{hc.node, 1}, rnd));
			const Ref dx = b.fSub(px, fracX);
			const Ref dy = b.fSub(py, fracY);
			const Ref dist = b.fSqrt(b.fAdd(b.fMul(dx, dx), b.fMul(dy, dy)));
			const Ref closer = b.fLt(dist, bestDist);
			bestDist = b.fSel(closer, dist, bestDist);
			bestCol = b.v3Sel(closer, Ref{hOut.node, 1}, bestCol);
			const Ref bp = b.sep2(bestPos);
			bestPos = b.v2(
					b.fSel(closer, b.fAdd(cellX, px), bp),
					b.fSel(closer, b.fAdd(cellY, py), Ref{bp.node, 1}));
		}
	}
	b.wire(bestDist, out, 0);
	b.wire(bestCol, out, 1);
	b.wire(bestPos, out, 2);
	return def;
}

CompositeNodeDef magicTextureGroup()
{
	CompositeNodeDef def;
	def.name = "Shader.Texture.MagicTexture";
	def.inputs = {
		{"uv", PortType::Vec2},
		{"scale", PortType::Float},
		{"distortion", PortType::Float},
	};
	def.outputs = {{"colour", PortType::Vec3}, {"factor", PortType::Float}};
	Builder b{def.nodes, def.links};
	const std::uint32_t in = b.add(NodeKind::GroupInput);
	const std::uint32_t out = b.add(NodeKind::GroupOutput);
	const Ref s = b.sep2(Ref{in, 0});
	const Ref sc = Ref{in, 1};
	const Ref dist = Ref{in, 2};
	Ref x = b.fSin(b.fMul(b.fAdd(s, Ref{s.node, 1}), sc));
	Ref y = b.fCos(b.fMul(b.fSub(s, Ref{s.node, 1}), sc));
	Ref z = b.fNeg(b.fCos(b.fMul(b.fAdd(s, Ref{s.node, 1}), sc)));
	const Ref x2 = b.fAdd(x, b.fMul(b.fSin(b.fMul(y, b.cFloat(3.14159f))), dist));
	const Ref y2 = b.fAdd(y, b.fMul(b.fCos(b.fMul(z, b.cFloat(3.14159f))), dist));
	const Ref z2 = b.fAdd(z, b.fMul(b.fSin(b.fMul(x, b.cFloat(3.14159f))), dist));
	const Ref r = b.fSat(b.fAdd(b.fMul(b.fSin(x2), b.cFloat(0.5f)), b.cFloat(0.5f)));
	const Ref g = b.fSat(b.fAdd(b.fMul(b.fCos(y2), b.cFloat(0.5f)), b.cFloat(0.5f)));
	const Ref bl = b.fSat(b.fAdd(b.fMul(b.fSin(z2), b.cFloat(0.5f)), b.cFloat(0.5f)));
	b.wire(b.v3(r, g, bl), out, 0);
	b.wire(b.fDiv(b.fAdd(b.fAdd(r, g), bl), b.cFloat(3.0f)), out, 1);
	return def;
}

CompositeNodeDef radialGradientGroup()
{
	CompositeNodeDef def;
	def.name = "Shader.Texture.RadialGradient";
	def.inputs = {{"uv", PortType::Vec2}};
	def.outputs = {
		{"radial", PortType::Float},
		{"spherical", PortType::Float},
		{"quadraticSphere", PortType::Float},
	};
	Builder b{def.nodes, def.links};
	const std::uint32_t in = b.add(NodeKind::GroupInput);
	const std::uint32_t out = b.add(NodeKind::GroupOutput);
	const Ref s = b.sep2(Ref{in, 0});
	const Ref dx = b.fSub(b.fMul(s, b.cFloat(2.0f)), b.cFloat(1.0f));
	const Ref dy = b.fSub(b.fMul(Ref{s.node, 1}, b.cFloat(2.0f)), b.cFloat(1.0f));
	const Ref angle = b.fAtan2(dy, dx);
	const Ref radial = b.fFract(b.fAdd(b.fDiv(angle, b.cFloat(2.0f * kPi)), b.cFloat(0.5f)));
	const Ref rSq = b.fAdd(b.fMul(dx, dx), b.fMul(dy, dy));
	const Ref spherical = b.fSat(b.fOneMinus(b.fSqrt(rSq)));
	const Ref quadSphere = b.fSat(b.fOneMinus(rSq));
	b.wire(radial, out, 0);
	b.wire(spherical, out, 1);
	b.wire(quadSphere, out, 2);
	return def;
}

CompositeNodeDef colorBlendMultiplyGroup()
{
	CompositeNodeDef def;
	def.name = "Shader.Color.BlendMultiply";
	def.inputs = {
		{"colourA", PortType::Colour},
		{"colourB", PortType::Colour},
		{"factor", PortType::Float},
	};
	def.outputs = {{"result", PortType::Colour}};
	Builder b{def.nodes, def.links};
	const std::uint32_t in = b.add(NodeKind::GroupInput);
	const std::uint32_t out = b.add(NodeKind::GroupOutput);
	const Ref prod = b.call(NodeKind::Multiply, {Ref{in, 0}, Ref{in, 1}});
	b.wire(b.call(NodeKind::Mix, {Ref{in, 0}, prod, b.fSat(Ref{in, 2})}), out, 0);
	return def;
}

CompositeNodeDef colorBlendScreenGroup()
{
	CompositeNodeDef def;
	def.name = "Shader.Color.BlendScreen";
	def.inputs = {
		{"colourA", PortType::Colour},
		{"colourB", PortType::Colour},
		{"factor", PortType::Float},
	};
	def.outputs = {{"result", PortType::Colour}};
	Builder b{def.nodes, def.links};
	const std::uint32_t in = b.add(NodeKind::GroupInput);
	const std::uint32_t out = b.add(NodeKind::GroupOutput);
	const Ref one = b.cVec4(1.0f, 1.0f, 1.0f, 1.0f);
	const Ref invA = b.call(NodeKind::Subtract, {one, Ref{in, 0}});
	const Ref invB = b.call(NodeKind::Subtract, {one, Ref{in, 1}});
	const Ref scr = b.call(NodeKind::Subtract, {one, b.call(NodeKind::Multiply, {invA, invB})});
	b.wire(b.call(NodeKind::Mix, {Ref{in, 0}, scr, b.fSat(Ref{in, 2})}), out, 0);
	return def;
}

CompositeNodeDef colorBlendOverlayGroup()
{
	CompositeNodeDef def;
	def.name = "Shader.Color.BlendOverlay";
	def.inputs = {
		{"colourA", PortType::Colour},
		{"colourB", PortType::Colour},
		{"factor", PortType::Float},
	};
	def.outputs = {{"result", PortType::Colour}};
	Builder b{def.nodes, def.links};
	const std::uint32_t in = b.add(NodeKind::GroupInput);
	const std::uint32_t out = b.add(NodeKind::GroupOutput);
	const Ref a = b.sep4(Ref{in, 0});
	const Ref bb = b.sep4(Ref{in, 1});
	const auto ch = [&](Ref ca, Ref cb) {
		const Ref lo = b.fMul(b.fMul(b.cFloat(2.0f), ca), cb);
		const Ref hi = b.fOneMinus(b.fMul(b.fMul(b.cFloat(2.0f), b.fOneMinus(ca)), b.fOneMinus(cb)));
		return b.fSel(b.fLt(ca, b.cFloat(0.5f)), lo, hi);
	};
	const Ref ov = b.v4(ch(a, bb), ch(Ref{a.node, 1}, Ref{bb.node, 1}),
			ch(Ref{a.node, 2}, Ref{bb.node, 2}), Ref{a.node, 3});
	b.wire(b.call(NodeKind::Mix, {Ref{in, 0}, ov, b.fSat(Ref{in, 2})}), out, 0);
	return def;
}

CompositeNodeDef blackbodyGroup()
{
	CompositeNodeDef def;
	def.name = "Shader.Color.Blackbody";
	def.inputs = {{"kelvin", PortType::Float}};
	def.outputs = {{"colour", PortType::Vec3}};
	Builder b{def.nodes, def.links};
	const std::uint32_t in = b.add(NodeKind::GroupInput);
	const std::uint32_t out = b.add(NodeKind::GroupOutput);
	const Ref t = b.fDiv(b.fClamp(Ref{in, 0}, b.cFloat(1000.0f), b.cFloat(15000.0f)),
			b.cFloat(100.0f));
	const Ref warm = b.fOneMinus(b.fLt(b.cFloat(66.0f), t));
	const Ref r = b.fSel(warm, b.cFloat(1.0f),
			b.fSat(b.fMul(b.fPow(b.fMax(b.fSub(t, b.cFloat(60.0f)), b.cFloat(1e-3f)),
					b.cFloat(-0.1332047592f)), b.cFloat(329.698727446f / 255.0f))));
	const Ref gLo = b.fSat(b.fSub(b.fMul(b.fLog(b.fMax(t, b.cFloat(1.0f))),
			b.cFloat(99.4708025861f / 255.0f)), b.cFloat(161.1195681661f / 255.0f)));
	const Ref gHi = b.fSat(b.fMul(b.fPow(b.fMax(b.fSub(t, b.cFloat(60.0f)), b.cFloat(1e-3f)),
			b.cFloat(-0.0755148492f)), b.cFloat(288.1221695283f / 255.0f)));
	const Ref g = b.fSel(warm, gLo, gHi);
	const Ref bHi = b.fSel(b.fLt(t, b.cFloat(19.0f)), b.cFloat(0.0f),
			b.fSat(b.fSub(b.fMul(b.fLog(b.fMax(b.fSub(t, b.cFloat(10.0f)), b.cFloat(1.0f))),
					b.cFloat(138.5177312231f / 255.0f)), b.cFloat(305.0447927307f / 255.0f))));
	const Ref bl = b.fSel(warm, bHi, b.cFloat(1.0f));
	// Convert sRGB fit to linear RGB.
	b.wire(b.v3(b.fPow(r, b.cFloat(2.2f)), b.fPow(g, b.cFloat(2.2f)),
			b.fPow(bl, b.cFloat(2.2f))), out, 0);
	return def;
}

CompositeNodeDef wavelengthGroup()
{
	CompositeNodeDef def;
	def.name = "Shader.Color.Wavelength";
	def.inputs = {{"nanometres", PortType::Float}};
	def.outputs = {{"colour", PortType::Vec3}};
	Builder b{def.nodes, def.links};
	const std::uint32_t in = b.add(NodeKind::GroupInput);
	const std::uint32_t out = b.add(NodeKind::GroupOutput);
	const Ref wl = Ref{in, 0};
	const Ref r = b.fSat(b.fMax(
			b.fMin(b.fDiv(b.fSub(b.cFloat(440.0f), wl), b.cFloat(60.0f)),
					b.fLt(wl, b.cFloat(440.0f))),
			b.fSat(b.fDiv(b.fSub(wl, b.cFloat(510.0f)), b.cFloat(70.0f)))));
	const Ref g = b.fSat(b.fMin(
			b.fDiv(b.fSub(wl, b.cFloat(440.0f)), b.cFloat(50.0f)),
			b.fDiv(b.fSub(b.cFloat(645.0f), wl), b.cFloat(65.0f))));
	const Ref bl = b.fSat(b.fMin(
			b.fDiv(b.fSub(wl, b.cFloat(380.0f)), b.cFloat(60.0f)),
			b.fDiv(b.fSub(b.cFloat(510.0f), wl), b.cFloat(20.0f))));
	const Ref inRange = b.fMul(
			b.fOneMinus(b.fLt(wl, b.cFloat(380.0f))),
			b.fOneMinus(b.fLt(b.cFloat(780.0f), wl)));
	const Ref loFade = b.fSat(b.fAdd(b.cFloat(0.3f),
			b.fMul(b.cFloat(0.7f), b.fDiv(b.fSub(wl, b.cFloat(380.0f)), b.cFloat(40.0f)))));
	const Ref hiFade = b.fSat(b.fAdd(b.cFloat(0.3f),
			b.fMul(b.cFloat(0.7f), b.fDiv(b.fSub(b.cFloat(780.0f), wl), b.cFloat(80.0f)))));
	const Ref atten = b.fMul(inRange, b.fMin(loFade, hiFade));
	b.wire(b.v3Scale(b.v3(r, g, bl), atten), out, 0);
	return def;
}

CompositeNodeDef squeezeValueGroup()
{
	CompositeNodeDef def;
	def.name = "Shader.Math.Squeeze";
	def.inputs = {
		{"value", PortType::Float},
		{"width", PortType::Float},
		{"center", PortType::Float},
	};
	def.outputs = {{"result", PortType::Float}};
	Builder b{def.nodes, def.links};
	const std::uint32_t in = b.add(NodeKind::GroupInput);
	const std::uint32_t out = b.add(NodeKind::GroupOutput);
	const Ref x = b.fMul(b.fSub(Ref{in, 0}, Ref{in, 2}), Ref{in, 1});
	const Ref clamped = b.fClamp(b.fNeg(x), b.cFloat(-40.0f), b.cFloat(40.0f));
	b.wire(b.fDiv(b.cFloat(1.0f), b.fAdd(b.cFloat(1.0f), b.fExp(clamped))), out, 0);
	return def;
}

CompositeNodeDef smoothMapRangeGroup()
{
	CompositeNodeDef def;
	def.name = "Shader.Math.SmoothMapRange";
	def.inputs = {
		{"value", PortType::Float},
		{"fromMin", PortType::Float},
		{"fromMax", PortType::Float},
		{"toMin", PortType::Float},
		{"toMax", PortType::Float},
	};
	def.outputs = {{"result", PortType::Float}};
	Builder b{def.nodes, def.links};
	const std::uint32_t in = b.add(NodeKind::GroupInput);
	const std::uint32_t out = b.add(NodeKind::GroupOutput);
	const Ref span = b.fSub(Ref{in, 2}, Ref{in, 1});
	const Ref safeSpan = b.fSel(b.fLt(b.fAbs(span), b.cFloat(1e-6f)), b.cFloat(1.0f), span);
	const Ref t = b.fSat(b.fDiv(b.fSub(Ref{in, 0}, Ref{in, 1}), safeSpan));
	const Ref s = b.fMul(b.fMul(t, t), b.fSub(b.cFloat(3.0f), b.fMul(b.cFloat(2.0f), t)));
	b.wire(b.fMix(Ref{in, 3}, Ref{in, 4}, s), out, 0);
	return def;
}

CompositeNodeDef mapping3dGroup()
{
	CompositeNodeDef def;
	def.name = "Shader.Vector.Mapping3D";
	def.inputs = {
		{"vector", PortType::Vec3},
		{"location", PortType::Vec3},
		{"rotation", PortType::Vec3},
		{"scale", PortType::Vec3},
	};
	def.outputs = {{"result", PortType::Vec3}};
	Builder b{def.nodes, def.links};
	const std::uint32_t in = b.add(NodeKind::GroupInput);
	const std::uint32_t out = b.add(NodeKind::GroupOutput);
	const Ref sv = b.sep3(b.v3Mul(Ref{in, 0}, Ref{in, 3}));
	const Ref r = b.sep3(Ref{in, 2});
	const Ref cx = b.fCos(r);
	const Ref sx = b.fSin(r);
	const Ref cy = b.fCos(Ref{r.node, 1});
	const Ref sy = b.fSin(Ref{r.node, 1});
	const Ref cz = b.fCos(Ref{r.node, 2});
	const Ref sz = b.fSin(Ref{r.node, 2});
	// Rotate X
	const Ref x1 = sv;
	const Ref y1 = b.fSub(b.fMul(Ref{sv.node, 1}, cx), b.fMul(Ref{sv.node, 2}, sx));
	const Ref z1 = b.fAdd(b.fMul(Ref{sv.node, 1}, sx), b.fMul(Ref{sv.node, 2}, cx));
	// Rotate Y
	const Ref x2 = b.fAdd(b.fMul(x1, cy), b.fMul(z1, sy));
	const Ref y2 = y1;
	const Ref z2 = b.fSub(b.fMul(z1, cy), b.fMul(x1, sy));
	// Rotate Z
	const Ref x3 = b.fSub(b.fMul(x2, cz), b.fMul(y2, sz));
	const Ref y3 = b.fAdd(b.fMul(x2, sz), b.fMul(y2, cz));
	const Ref z3 = z2;
	b.wire(b.v3Add(b.v3(x3, y3, z3), Ref{in, 1}), out, 0);
	return def;
}

CompositeNodeDef vectorRotateAxisAngleGroup()
{
	CompositeNodeDef def;
	def.name = "Shader.Vector.RotateAxisAngle";
	def.inputs = {
		{"vector", PortType::Vec3},
		{"axis", PortType::Vec3},
		{"angle", PortType::Float},
	};
	def.outputs = {{"result", PortType::Vec3}};
	Builder b{def.nodes, def.links};
	const std::uint32_t in = b.add(NodeKind::GroupInput);
	const std::uint32_t out = b.add(NodeKind::GroupOutput);
	const Ref v{in, 0};
	const Ref k = b.v3NormalizeOr(Ref{in, 1}, b.cVec3(0.0f, 0.0f, 1.0f));
	const Ref c = b.fCos(Ref{in, 2});
	const Ref s = b.fSin(Ref{in, 2});
	const Ref term1 = b.v3Scale(v, c);
	const Ref term2 = b.v3Scale(b.v3Cross(k, v), s);
	const Ref term3 = b.v3Scale(k, b.fMul(b.v3Dot(k, v), b.fOneMinus(c)));
	b.wire(b.v3Add(b.v3Add(term1, term2), term3), out, 0);
	return def;
}

CompositeNodeDef toonDiffuseGroup()
{
	CompositeNodeDef def;
	def.name = "Shader.Shading.ToonDiffuse";
	def.inputs = {
		{"normal", PortType::Vec3},
		{"lightDir", PortType::Vec3},
		{"size", PortType::Float},
		{"smooth", PortType::Float},
	};
	def.outputs = {{"factor", PortType::Float}};
	Builder b{def.nodes, def.links};
	const std::uint32_t in = b.add(NodeKind::GroupInput);
	const std::uint32_t out = b.add(NodeKind::GroupOutput);
	const Ref n = b.v3NormalizeOr(Ref{in, 0}, b.cVec3(0.0f, 1.0f, 0.0f));
	const Ref l = b.v3NormalizeOr(Ref{in, 1}, b.cVec3(0.0f, 1.0f, 0.0f));
	const Ref nDotL = b.v3Dot(n, l);
	const Ref edge = b.fSub(b.cFloat(1.0f), b.fClamp(Ref{in, 2}, b.cFloat(0.0f), b.cFloat(1.0f)));
	const Ref halfSmooth = b.fMax(b.fMul(b.fSat(Ref{in, 3}), b.cFloat(0.5f)), b.cFloat(1e-4f));
	const Ref t = b.fSat(b.fDiv(b.fSub(nDotL, b.fSub(edge, halfSmooth)),
			b.fMul(halfSmooth, b.cFloat(2.0f))));
	b.wire(b.fMul(b.fMul(t, t), b.fSub(b.cFloat(3.0f), b.fMul(b.cFloat(2.0f), t))), out, 0);
	return def;
}

std::vector<CompositeNodeDef> allBuiltinGroups()
{
	// Dependency order: leaf groups first, then nested composites.
	return {
		ggxAlphaGroup(),
		distributionGgxGroup(),
		visibilitySmithGgxGroup(),
		fresnelSchlickRgbGroup(),
		integrateBrdfGroup(),
		specularMultiscatterGroup(),
		multiBounceAoGroup(),
		horizonFadeGroup(),
		specularOcclusionGroup(),
		blendDetailNormalRnmGroup(),
		interleavedGradientNoiseGroup(),
		distanceFogGroup(),
		shadowVisibility2x2PcfGroup(),
		shadowVisibilityCascaded2x2PcfGroup(),
		shadeDirectionalPbrGroup(),
		refractionDirectionGroup(),
		iblCubeFaceUvGroup(),
		iblEvaluatePrefilteredGroup(),
		punctualLightStepGroup(),
		clusteredPunctualGroup(),
		rectAreaLightGroup(),
		mapRangeGroup(),
		invertColorGroup(),
		brightContrastGroup(),
		gammaGroup(),
		rgbToHsvGroup(),
		hsvToRgbGroup(),
		hueSaturationValueGroup(),
		colorRamp3Group(),
		layerWeightGroup(),
		gradientTextureGroup(),
		waveTextureGroup(),
		brickTextureGroup(),
		bumpGroup(),
		vectorRotateZGroup(),
		whiteNoise2dGroup(),
		whiteNoise3dGroup(),
		fbmNoise2dGroup(),
		voronoi2dGroup(),
		magicTextureGroup(),
		radialGradientGroup(),
		colorBlendMultiplyGroup(),
		colorBlendScreenGroup(),
		colorBlendOverlayGroup(),
		blackbodyGroup(),
		wavelengthGroup(),
		squeezeValueGroup(),
		smoothMapRangeGroup(),
		mapping3dGroup(),
		vectorRotateAxisAngleGroup(),
		toonDiffuseGroup(),
	};
}

void installBuiltinGroups(Graph& graph)
{
	for (CompositeNodeDef def : allBuiltinGroups()) {
		if (findGroup(graph, def.name) == nullptr) {
			graph.groups.push_back(std::move(def));
		}
	}
}

Graph buildLambertCoreGraph(const LambertCoreOptions& options)
{
	Graph graph;
	installBuiltinGroups(graph);
	Builder b{graph.nodes, graph.links};

	// Frame and mesh inputs.
	const std::uint32_t frameId = b.add(NodeKind::FrameLighting);
	const Ref lightDir{frameId, 0};
	const Ref lightCol{frameId, 1};
	const Ref ambientCol{frameId, 2};
	const Ref ambShadow{frameId, 3};
	const Ref camPos{frameId, 4};
	const Ref fogCol{frameId, 5};
	const Ref fogDensity{frameId, 6};
	const Ref lightVp{frameId, 7};
	const Ref shadowParams{frameId, 8};
	const Ref envParams{frameId, 9};
	const Ref cascadeSplits{frameId, 10};
	const Ref lightVp1{frameId, 11};
	const Ref lightVp2{frameId, 12};
	const Ref shadowAtlas{frameId, 15};

	const std::uint32_t geomId = b.add(NodeKind::Geometry);
	const Ref worldPos{geomId, 0};
	const Ref geomNormal{geomId, 1};
	const Ref geomTangent{geomId, 2};
	const Ref vertColour{geomId, 3};

	const std::uint32_t tcId = b.add(NodeKind::TexCoord);
	const Ref uv0{tcId, 0};

	// Material uniform parameters:
	//   param 0: (metallic, roughness, normalScale, alphaCutoff)
	//   param 1: baseColour factor RGBA
	//   param 2: emissive RGB + strength (only when useEmissive)
	const Ref matParams = b.sep4(Ref{b.add(NodeKind::UniformParam,
			{0.0f, 0.0f, 0.5f, 1.0f, 0.5f}), 0});
	const Ref baseFactor = Ref{b.add(NodeKind::UniformParam,
			{1.0f, 1.0f, 1.0f, 1.0f, 1.0f}), 0};

	// Base colour map (slot paramIndex 1) or factor * vertex colour.
	Ref tinted;
	if (options.useBaseColourMap) {
		const Ref baseTex = Ref{b.add(NodeKind::TextureInput, {1.0f}), 0};
		const Ref baseSample = b.call(NodeKind::TextureSample, {baseTex, uv0});
		const Ref baseLin = b.call(NodeKind::SrgbToLinear, {baseSample});
		tinted = b.call(NodeKind::Multiply,
				{b.call(NodeKind::Multiply, {baseLin, baseFactor}), vertColour});
	} else {
		tinted = b.call(NodeKind::Multiply, {baseFactor, vertColour});
	}
	const Ref ts = b.sep4(tinted);
	const Ref albedo = b.v3Sat(b.v3(ts, Ref{ts.node, 1}, Ref{ts.node, 2}));
	const Ref opacity = b.fSat(Ref{ts.node, 3});

	// Metallic-roughness map (slot paramIndex 2; glTF G=roughness, B=metallic) or scalar params.
	Ref metallic = b.fSat(matParams);
	Ref roughness = b.fSat(Ref{matParams.node, 1});
	if (options.useMetallicRoughnessMap) {
		const Ref mrTex = Ref{b.add(NodeKind::TextureInput, {2.0f}), 0};
		const Ref mrSample = b.sep4(b.call(NodeKind::TextureSample, {mrTex, uv0}));
		metallic = b.fSat(b.fMul(matParams, Ref{mrSample.node, 2}));
		roughness = b.fSat(b.fMul(Ref{matParams.node, 1}, Ref{mrSample.node, 1}));
	}

	// Optional emissive map (paramIndex 5, UniformParam 2).
	Ref emissive = b.cVec3(0.0f, 0.0f, 0.0f);
	if (options.useEmissive) {
		const Ref emParams = b.sep4(Ref{b.add(NodeKind::UniformParam,
				{2.0f, 0.0f, 0.0f, 0.0f, 0.0f}), 0});
		const Ref emTex = Ref{b.add(NodeKind::TextureInput, {5.0f}), 0};
		const Ref emLin = b.sep4(b.call(NodeKind::SrgbToLinear,
				{b.call(NodeKind::TextureSample, {emTex, uv0})}));
		const Ref emRgb = b.v3(emLin, Ref{emLin.node, 1}, Ref{emLin.node, 2});
		const Ref emFac = b.v3(emParams, Ref{emParams.node, 1}, Ref{emParams.node, 2});
		const Ref emScale = b.fMul(Ref{emParams.node, 3}, b.cFloat(100.0f));
		emissive = b.v3Scale(b.v3Mul(emRgb, emFac), emScale);
	}

	const Ref ior = b.cFloat(1.5f);
	Ref litRadiance = albedo;
	Ref ambContrib = b.cVec3(0.0f, 0.0f, 0.0f);
	Ref ambSpecShare = b.cFloat(0.0f);
	const Ref viewDelta = b.v3Sub(camPos, worldPos);

	if (!options.unlit) {
		// Optional tangent-space normal map (paramIndex 3).
		Ref shadingNormal = geomNormal;
		if (options.useNormalMap) {
			const Ref nTex = Ref{b.add(NodeKind::TextureInput, {3.0f}), 0};
			const Ref nSample = b.sep4(b.call(NodeKind::TextureSample, {nTex, uv0}));
			const Ref nRgb = b.v3(nSample, Ref{nSample.node, 1}, Ref{nSample.node, 2});
			shadingNormal = b.call(NodeKind::NormalMap,
					{nRgb, geomNormal, geomTangent, Ref{matParams.node, 2}});
		}

		// Optional ambient occlusion map (paramIndex 4).
		Ref occlusion = b.cFloat(1.0f);
		if (options.useOcclusion) {
			const Ref aoTex = Ref{b.add(NodeKind::TextureInput, {4.0f}), 0};
			const Ref aoSample = b.sep4(b.call(NodeKind::TextureSample, {aoTex, uv0}));
			occlusion = b.fSat(aoSample);
		}

		const Ref viewDir = b.v3NormalizeOr(viewDelta, b.cVec3(0.0f, 0.0f, 1.0f));
		const Ref nDotL = b.fSat(b.v3Dot(shadingNormal, b.v3NormalizeOr(lightDir, b.cVec3(0, 1, 0))));

		// Optional directional shadow map (paramIndex 0).
		Ref shadowVis = b.cFloat(1.0f);
		if (options.useShadows) {
			const Ref shadowTex = Ref{b.add(NodeKind::TextureInput, {0.0f}), 0};
			if (options.useCascadedShadows) {
				shadowVis = b.groupCall("Lotte.Shadow.CascadedPcf2x2",
						{shadowTex, lightVp, lightVp1, lightVp2, shadowParams,
								cascadeSplits, shadowAtlas, worldPos, camPos, nDotL});
			} else {
				shadowVis = b.groupCall("Lotte.Shadow.DirectionalPcf2x2",
						{shadowTex, lightVp, shadowParams, worldPos, nDotL});
			}
		}

		const IblMode effectiveIbl = (options.iblMode != IblMode::None)
				? options.iblMode
				: (options.useIbl ? IblMode::Auto : IblMode::None);
		const Ref aoRgb = options.useOcclusion
				? b.groupCall("Lotte.Pbr.MultiBounceAO", {occlusion, albedo})
				: b.cVec3(1.0f, 1.0f, 1.0f);
		// Skip computing unused hemisphere ambient inside ShadeDirectional when IBL replaces it.
		const Ref dirAmbient = (effectiveIbl == IblMode::Prefiltered || effectiveIbl == IblMode::RawCube)
				? b.cVec3(0.0f, 0.0f, 0.0f)
				: ambientCol;
		const Ref shadeOut = b.groupCall("Lotte.Pbr.ShadeDirectional",
				{albedo, metallic, roughness, ior, shadingNormal, viewDir, lightDir, lightCol,
						dirAmbient, occlusion, shadowVis, ambShadow});
		litRadiance = shadeOut;
		ambContrib = Ref{shadeOut.node, 1};

		if (effectiveIbl == IblMode::Prefiltered) {
			const Ref irrArr = Ref{b.add(NodeKind::Texture2DArrayInput, {11.0f}), 0};
			const Ref prefArr = Ref{b.add(NodeKind::Texture2DArrayInput, {12.0f}), 0};
			const Ref brdfLut = Ref{b.add(NodeKind::TextureInput, {13.0f}), 0};
			const Ref envS = b.sep4(envParams);
			const Ref envInt{envS.node, 1};
			const Ref maxSpecMip{envS.node, 3};
			const Ref f0 = b.v3Mix(b.cVec3(kDielectricF0, kDielectricF0, kDielectricF0), albedo, metallic);
			const Ref nDotV = b.fSat(b.v3Dot(shadingNormal, viewDir));
			const Ref refl = b.v3Reflect(b.v3Scale(viewDir, b.cFloat(-1.0f)), shadingNormal);
			const Ref specMip = b.fMul(roughness, maxSpecMip);

			const Ref irrFace = b.groupCall("Lotte.Ibl.CubeFaceUv", {shadingNormal});
			const Ref irrSample = b.sep4(b.call(NodeKind::SampleTexture2DArrayLod,
					{irrArr, irrFace, Ref{irrFace.node, 1}, b.cFloat(0.0f)}));
			const Ref diffIrr = b.v3(irrSample, Ref{irrSample.node, 1}, Ref{irrSample.node, 2});

			const Ref prefFace = b.groupCall("Lotte.Ibl.CubeFaceUv", {refl});
			const Ref prefSample = b.sep4(b.call(NodeKind::SampleTexture2DArrayLod,
					{prefArr, prefFace, Ref{prefFace.node, 1}, specMip}));
			const Ref prefiltered = b.v3(prefSample, Ref{prefSample.node, 1}, Ref{prefSample.node, 2});

			const Ref brdfTex = b.sep4(b.call(NodeKind::TextureSampleLod,
					{brdfLut, b.v2(roughness, nDotV), b.cFloat(0.0f)}));
			const Ref ms = b.groupCall("Lotte.Pbr.SpecularMultiscatter",
					{f0, b.v2(brdfTex, Ref{brdfTex.node, 1})});
			const Ref hFade = b.groupCall("Lotte.Pbr.HorizonFade", {refl, geomNormal});
			const Ref diffIbl = b.v3Scale(b.v3Mul(albedo, diffIrr),
					b.fMul(b.fOneMinus(metallic), envInt));
			const Ref specTint = b.v3Add(b.v3Scale(f0, brdfTex),
					b.v3(Ref{brdfTex.node, 1}, Ref{brdfTex.node, 1}, Ref{brdfTex.node, 1}));
			const Ref specIbl = b.v3Scale(b.v3Mul(b.v3Mul(prefiltered, specTint), ms),
					b.fMul(envInt, hFade));
			const Ref iblTotal = b.v3Add(diffIbl, specIbl);
			const Ref diffS = b.sep3(diffIbl);
			const Ref specS = b.sep3(specIbl);
			const Ref diffLum = b.call(NodeKind::Luminance,
					{b.v4(diffS, Ref{diffS.node, 1}, Ref{diffS.node, 2}, b.cFloat(1.0f))});
			const Ref specLum = b.call(NodeKind::Luminance,
					{b.v4(specS, Ref{specS.node, 1}, Ref{specS.node, 2}, b.cFloat(1.0f))});
			ambSpecShare = b.fDiv(specLum, b.fMax(b.fAdd(diffLum, specLum), b.cFloat(1e-5f)));
			ambContrib = b.v3Mul(b.v3Scale(iblTotal, b.fMix(b.cFloat(1.0f), shadowVis, ambShadow)),
					aoRgb);
			litRadiance = b.v3Add(litRadiance, ambContrib);
		} else if (effectiveIbl == IblMode::RawCube) {
			const Ref envCube = Ref{b.add(NodeKind::TextureCubeInput, {10.0f}), 0};
			const Ref envS = b.sep4(envParams);
			const Ref envInt{envS.node, 1};
			const Ref diffMip{envS.node, 2};
			const Ref maxSpecMip{envS.node, 3};
			const Ref f0 = b.v3Mix(b.cVec3(kDielectricF0, kDielectricF0, kDielectricF0), albedo, metallic);
			const Ref nDotV = b.fSat(b.v3Dot(shadingNormal, viewDir));
			const Ref refl = b.v3Reflect(b.v3Scale(viewDir, b.cFloat(-1.0f)), shadingNormal);
			const Ref specMip = b.fMul(roughness, maxSpecMip);

			const Ref irrRaw = b.sep4(b.call(NodeKind::SampleCubeLod, {envCube, shadingNormal, diffMip}));
			const Ref diffIrr = b.v3(irrRaw, Ref{irrRaw.node, 1}, Ref{irrRaw.node, 2});
			const Ref prefRaw = b.sep4(b.call(NodeKind::SampleCubeLod, {envCube, refl, specMip}));
			const Ref prefiltered = b.v3(prefRaw, Ref{prefRaw.node, 1}, Ref{prefRaw.node, 2});
			const Ref brdfVec = b.groupCall("Lotte.Pbr.IntegrateBrdf", {nDotV, roughness});
			const Ref brdfFit = b.sep2(brdfVec);
			const Ref ms = b.groupCall("Lotte.Pbr.SpecularMultiscatter", {f0, brdfVec});
			const Ref hFade = b.groupCall("Lotte.Pbr.HorizonFade", {refl, geomNormal});
			const Ref diffIbl = b.v3Scale(b.v3Mul(albedo, diffIrr),
					b.fMul(b.fOneMinus(metallic), envInt));
			const Ref specTint = b.v3Add(b.v3Scale(f0, brdfFit),
					b.v3(Ref{brdfFit.node, 1}, Ref{brdfFit.node, 1}, Ref{brdfFit.node, 1}));
			const Ref specIbl = b.v3Scale(b.v3Mul(b.v3Mul(prefiltered, specTint), ms),
					b.fMul(envInt, hFade));
			const Ref iblTotal = b.v3Add(diffIbl, specIbl);
			const Ref diffS = b.sep3(diffIbl);
			const Ref specS = b.sep3(specIbl);
			const Ref diffLum = b.call(NodeKind::Luminance,
					{b.v4(diffS, Ref{diffS.node, 1}, Ref{diffS.node, 2}, b.cFloat(1.0f))});
			const Ref specLum = b.call(NodeKind::Luminance,
					{b.v4(specS, Ref{specS.node, 1}, Ref{specS.node, 2}, b.cFloat(1.0f))});
			ambSpecShare = b.fDiv(specLum, b.fMax(b.fAdd(diffLum, specLum), b.cFloat(1e-5f)));
			ambContrib = b.v3Mul(b.v3Scale(iblTotal, b.fMix(b.cFloat(1.0f), shadowVis, ambShadow)),
					aoRgb);
			litRadiance = b.v3Add(litRadiance, ambContrib);
		} else if (effectiveIbl == IblMode::Auto) {
			const Ref envCube = Ref{b.add(NodeKind::TextureCubeInput, {10.0f}), 0};
			const Ref irrArr = Ref{b.add(NodeKind::Texture2DArrayInput, {11.0f}), 0};
			const Ref prefArr = Ref{b.add(NodeKind::Texture2DArrayInput, {12.0f}), 0};
			const Ref brdfLut = Ref{b.add(NodeKind::TextureInput, {13.0f}), 0};
			const Ref f0 = b.v3Mix(b.cVec3(kDielectricF0, kDielectricF0, kDielectricF0), albedo, metallic);
			const Ref iblOut = b.groupCall("Lotte.Ibl.EvaluatePrefiltered",
					{envCube, irrArr, prefArr, brdfLut, envParams, albedo, metallic, roughness, f0,
							shadingNormal, geomNormal, viewDir});
			const Ref iblMod = b.v3Mul(b.v3Scale(iblOut, b.fMix(b.cFloat(1.0f), shadowVis, ambShadow)),
					aoRgb);
			const Ref useEnv = b.fLt(b.cFloat(0.5f), b.sep4(envParams));
			const Ref replacedDiff = b.v3Sub(litRadiance, ambContrib);
			ambContrib = b.v3Sel(useEnv, iblMod, ambContrib);
			litRadiance = b.v3Add(replacedDiff, ambContrib);
			ambSpecShare = b.fSel(useEnv, Ref{iblOut.node, 1}, b.cFloat(0.0f));
		}

		if (options.useClusteredLights) {
			const Ref lightsBuf = Ref{b.add(NodeKind::StorageBufferInput, {0.0f, 0.0f}), 0};
			const Ref countsBuf = Ref{b.add(NodeKind::StorageBufferInput, {1.0f, 1.0f}), 0};
			const Ref indicesBuf = Ref{b.add(NodeKind::StorageBufferInput, {2.0f, 1.0f}), 0};
			const Ref screenPos = Ref{b.add(NodeKind::ScreenPosition), 0};
			const Ref screenDepth{screenPos.node, 1};
			const Ref clusterCfg = b.sep4(Ref{b.add(NodeKind::UniformParam,
					{3.0f, 0.1f, 100.0f, 32.0f, 0.0f}), 0});
			const Ref vpDims = b.sep4(Ref{b.add(NodeKind::UniformParam,
					{4.0f, 1920.0f, 1080.0f, 16.0f, 8.0f}), 0});
			const Ref f0 = b.v3Mix(b.cVec3(kDielectricF0, kDielectricF0, kDielectricF0), albedo, metallic);
			const Ref clustered = b.groupCall("Lotte.Lighting.ClusteredPunctual",
					{lightsBuf, countsBuf, indicesBuf, screenPos, screenDepth,
							b.v2(vpDims, Ref{vpDims.node, 1}),
							b.v3(Ref{vpDims.node, 2}, Ref{vpDims.node, 3}, b.cFloat(24.0f)),
							b.v4(clusterCfg, Ref{clusterCfg.node, 1}, Ref{clusterCfg.node, 2},
									Ref{clusterCfg.node, 3}),
							worldPos, shadingNormal, viewDir, albedo, f0,
							b.v2(metallic, roughness)});
			litRadiance = b.v3Add(litRadiance, clustered);
		}

		if (options.useAreaLight) {
			const Ref areaPw = Ref{b.add(NodeKind::UniformParam, {5.0f, 0.0f, 0.0f, 0.0f, 0.0f}), 0};
			const Ref areaRh = Ref{b.add(NodeKind::UniformParam, {6.0f, 1.0f, 0.0f, 0.0f, 0.0f}), 0};
			const Ref areaUp = Ref{b.add(NodeKind::UniformParam, {7.0f, 0.0f, 0.0f, 1.0f, 0.0f}), 0};
			const Ref areaCol = Ref{b.add(NodeKind::UniformParam, {8.0f, 0.0f, 0.0f, 0.0f, 0.0f}), 0};
			const Ref f0 = b.v3Mix(b.cVec3(kDielectricF0, kDielectricF0, kDielectricF0), albedo, metallic);
			const Ref area = b.groupCall("Lotte.Lighting.RectAreaLight",
					{worldPos, shadingNormal, viewDir, albedo, f0, b.v2(metallic, roughness),
							areaPw, areaRh, areaUp, areaCol});
			litRadiance = b.v3Add(litRadiance, area);
		}
	}

	const Ref litPlusEmissive = b.v3Add(litRadiance, emissive);

	Ref finalRadiance = litPlusEmissive;
	Ref finalAmbient = ambContrib;
	if (options.useFog && !options.unlit) {
		const Ref dist = b.call(NodeKind::Vec3Length, {viewDelta});
		const Ref fogOut = b.groupCall("Lotte.Forward.DistanceFog",
				{litPlusEmissive, fogCol, fogDensity, dist});
		finalRadiance = fogOut;
		finalAmbient = b.v3Scale(ambContrib, b.fOneMinus(Ref{fogOut.node, 1}));
	}

	// `lambert_core.frag.hlsl` writes geometric normal to MRT1 (`outNormal`).
	const Ref outNormal = b.v3NormalizeOr(geomNormal, b.cVec3(0.0f, 1.0f, 0.0f));
	const std::uint32_t outId = b.add(NodeKind::ForwardOutput);
	b.wire(finalRadiance, outId, 0);
	b.wire(opacity, outId, 1);
	b.wire(outNormal, outId, 2);
	b.wire(roughness, outId, 3);
	b.wire(finalAmbient, outId, 4);
	b.wire(ambSpecShare, outId, 5);
	b.wire(ior, outId, 6);
	if (options.alphaMasked) {
		b.wire(Ref{matParams.node, 3}, outId, 7);
	}
	return graph;
}

Graph buildGbufferSurfaceGraph(const GbufferGraphOptions& options)
{
	Graph graph;
	installBuiltinGroups(graph);
	Builder b{graph.nodes, graph.links};

	const std::uint32_t geomId = b.add(NodeKind::Geometry);
	const Ref geomNormal{geomId, 1};
	const Ref geomTangent{geomId, 2};
	const Ref vertColour{geomId, 3};
	const Ref uv0{b.add(NodeKind::TexCoord), 0};

	const Ref matParams = b.sep4(Ref{b.add(NodeKind::UniformParam,
			{0.0f, 0.0f, 0.5f, 1.0f, 0.5f}), 0});
	const Ref baseFactor = Ref{b.add(NodeKind::UniformParam,
			{1.0f, 1.0f, 1.0f, 1.0f, 1.0f}), 0};

	Ref tinted;
	if (options.useBaseColourMap) {
		const Ref baseTex = Ref{b.add(NodeKind::TextureInput, {1.0f}), 0};
		const Ref baseLin = b.call(NodeKind::SrgbToLinear,
				{b.call(NodeKind::TextureSample, {baseTex, uv0})});
		tinted = b.call(NodeKind::Multiply,
				{b.call(NodeKind::Multiply, {baseLin, baseFactor}), vertColour});
	} else {
		tinted = b.call(NodeKind::Multiply, {baseFactor, vertColour});
	}

	Ref metallic = b.fSat(matParams);
	Ref roughness = b.fClamp(Ref{matParams.node, 1}, b.cFloat(kMinRoughness), b.cFloat(1.0f));
	if (options.useMetallicRoughnessMap) {
		const Ref mrTex = Ref{b.add(NodeKind::TextureInput, {2.0f}), 0};
		const Ref mrSample = b.sep4(b.call(NodeKind::TextureSample, {mrTex, uv0}));
		metallic = b.fSat(b.fMul(matParams, Ref{mrSample.node, 2}));
		roughness = b.fClamp(b.fMul(Ref{matParams.node, 1}, Ref{mrSample.node, 1}),
				b.cFloat(kMinRoughness), b.cFloat(1.0f));
	}

	Ref shadingNormal = geomNormal;
	if (options.useNormalMap && !options.unlit) {
		const Ref nTex = Ref{b.add(NodeKind::TextureInput, {3.0f}), 0};
		const Ref nSample = b.sep4(b.call(NodeKind::TextureSample, {nTex, uv0}));
		const Ref nRgb = b.v3(nSample, Ref{nSample.node, 1}, Ref{nSample.node, 2});
		shadingNormal = b.call(NodeKind::NormalMap,
				{nRgb, geomNormal, geomTangent, Ref{matParams.node, 2}});
	}

	Ref occlusion = b.cFloat(1.0f);
	if (options.useOcclusion) {
		const Ref aoTex = Ref{b.add(NodeKind::TextureInput, {4.0f}), 0};
		occlusion = b.fSat(b.sep4(b.call(NodeKind::TextureSample, {aoTex, uv0})));
	}

	Ref emissive = b.cVec4(0.0f, 0.0f, 0.0f, 0.0f);
	if (options.useEmissive) {
		const Ref emParams = b.sep4(Ref{b.add(NodeKind::UniformParam,
				{2.0f, 0.0f, 0.0f, 0.0f, 0.0f}), 0});
		const Ref emTex = Ref{b.add(NodeKind::TextureInput, {5.0f}), 0};
		const Ref emLin = b.sep4(b.call(NodeKind::SrgbToLinear,
				{b.call(NodeKind::TextureSample, {emTex, uv0})}));
		const Ref emRgb = b.v3Scale(
				b.v3Mul(b.v3(emLin, Ref{emLin.node, 1}, Ref{emLin.node, 2}),
						b.v3(emParams, Ref{emParams.node, 1}, Ref{emParams.node, 2})),
				b.fMul(Ref{emParams.node, 3}, b.cFloat(100.0f)));
		const Ref es = b.sep3(emRgb);
		emissive = b.v4(es, Ref{es.node, 1}, Ref{es.node, 2}, b.cFloat(0.0f));
	}

	const std::uint32_t outId = b.add(NodeKind::SurfaceOutput);
	b.wire(tinted, outId, 0);
	b.wire(metallic, outId, 1);
	b.wire(roughness, outId, 2);
	b.wire(shadingNormal, outId, 3);
	b.wire(emissive, outId, 4);
	b.wire(occlusion, outId, 5);
	b.wire(b.cFloat(options.unlit ? 1.0f : 0.0f), outId, 6);
	if (options.alphaMasked) {
		b.wire(Ref{matParams.node, 3}, outId, 7);
	}
	return graph;
}

} // namespace Spirv::Graph::Builtins
