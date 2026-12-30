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
	Ref fFloor(Ref v) { return call(NodeKind::FloatFloor, {v}); }
	Ref fFract(Ref v) { return call(NodeKind::FloatFract, {v}); }
	Ref fNeg(Ref v) { return call(NodeKind::FloatNegate, {v}); }
	Ref fOneMinus(Ref v) { return call(NodeKind::FloatOneMinus, {v}); }
	Ref fLt(Ref a, Ref b) { return call(NodeKind::FloatLessThan, {a, b}); }
	Ref fSel(Ref cond, Ref t, Ref f) { return call(NodeKind::FloatSelect, {cond, t, f}); }
	Ref fSat(Ref v) { return fClamp(v, cFloat(0.0f), cFloat(1.0f)); }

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
	Ref v3Norm(Ref v) { return call(NodeKind::Vec3Normalize, {v}); }
	Ref v3Sel(Ref cond, Ref t, Ref f) { return call(NodeKind::Vec3Select, {cond, t, f}); }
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

	// F0 from IOR (fallback matches kDielectricF0=0.04 at ior=1.5).
	const Ref iorRatio = b.fDiv(b.fSub(ior, b.cFloat(1.0f)), b.fAdd(ior, b.cFloat(1.0f)));
	const Ref dieF0 = b.fMax(b.fMul(iorRatio, iorRatio), b.cFloat(0.0f));
	const Ref f0Die = b.v3(dieF0, dieF0, dieF0);
	const Ref f0 = b.v3Mix(f0Die, albedo, metallic);

	const Ref fres = b.groupCall("Lotte.Pbr.FresnelSchlickRgb", {vDotH, f0});
	const Ref brdf = b.groupCall("Lotte.Pbr.IntegrateBrdf", {nDotV, roughness});
	const Ref ms = b.groupCall("Lotte.Pbr.SpecularMultiscatter", {f0, brdf});

	const Ref specular = b.v3Mul(b.v3Scale(fres, b.fMul(d, smith)), ms);
	const Ref oneMinusF = b.v3Sub(b.cVec3(1.0f, 1.0f, 1.0f), fres);
	const Ref oneMinusM = b.fOneMinus(metallic);
	const Ref diffuse = b.v3Scale(b.v3Mul(oneMinusF, albedo), b.fMul(oneMinusM, b.cFloat(kPiInverse)));
	const Ref directLight = b.v3Scale(lightColour, b.fMul(nDotL, vis));
	const Ref direct = b.v3Mul(b.v3Add(diffuse, specular), directLight);

	// Ambient with hemisphere modulation, shadow weight and coloured multi-bounce AO.
	const Ref ny = Ref{b.sep3(n).node, 1};
	const Ref hemi = b.fAdd(b.cFloat(0.75f), b.fMul(ny, b.cFloat(0.35f)));
	const Ref ambBase = b.v3Scale(b.v3Mul(albedo, b.v3Scale(ambientIn, hemi)), oneMinusM);
	const Ref ambVis = b.fMix(b.cFloat(1.0f), vis, ambShadow);
	const Ref aoRgb = b.groupCall("Lotte.Pbr.MultiBounceAO", {occlusion, albedo});
	const Ref ambContrib = b.v3Mul(b.v3Scale(ambBase, ambVis), aoRgb);

	(void)kDielectricF0;
	b.wire(b.v3Add(direct, ambContrib), out, 0);
	b.wire(ambContrib, out, 1);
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
		shadeDirectionalPbrGroup(),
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

	// Base colour map (always bound, slot paramIndex 1).
	const Ref baseTex = Ref{b.add(NodeKind::TextureInput, {1.0f}), 0};
	const Ref baseSample = b.call(NodeKind::TextureSample, {baseTex, uv0});
	const Ref baseLin = b.call(NodeKind::SrgbToLinear, {baseSample});
	const Ref tinted = b.call(NodeKind::Multiply,
			{b.call(NodeKind::Multiply, {baseLin, baseFactor}), vertColour});
	const Ref ts = b.sep4(tinted);
	const Ref albedo = b.v3Sat(b.v3(ts, Ref{ts.node, 1}, Ref{ts.node, 2}));
	const Ref opacity = b.fSat(Ref{ts.node, 3});

	// Metallic-roughness map (always bound, slot paramIndex 2; glTF G=roughness, B=metallic).
	const Ref mrTex = Ref{b.add(NodeKind::TextureInput, {2.0f}), 0};
	const Ref mrSample = b.sep4(b.call(NodeKind::TextureSample, {mrTex, uv0}));
	const Ref metallic = b.fSat(b.fMul(matParams, Ref{mrSample.node, 2}));
	const Ref roughness = b.fSat(b.fMul(Ref{matParams.node, 1}, Ref{mrSample.node, 1}));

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

	const Ref viewDelta = b.v3Sub(camPos, worldPos);
	const Ref viewDir = b.v3NormalizeOr(viewDelta, b.cVec3(0.0f, 0.0f, 1.0f));
	const Ref nDotL = b.fSat(b.v3Dot(shadingNormal, b.v3NormalizeOr(lightDir, b.cVec3(0, 1, 0))));

	// Optional directional shadow map (paramIndex 0).
	Ref shadowVis = b.cFloat(1.0f);
	if (options.useShadows) {
		const Ref shadowTex = Ref{b.add(NodeKind::TextureInput, {0.0f}), 0};
		shadowVis = b.groupCall("Lotte.Shadow.DirectionalPcf2x2",
				{shadowTex, lightVp, shadowParams, worldPos, nDotL});
	}

	const Ref ior = b.cFloat(1.5f);
	const Ref shadeOut = b.groupCall("Lotte.Pbr.ShadeDirectional",
			{albedo, metallic, roughness, ior, shadingNormal, viewDir, lightDir, lightCol,
					ambientCol, occlusion, shadowVis, ambShadow});
	const Ref litPlusEmissive = b.v3Add(shadeOut, emissive);
	const Ref ambContrib{shadeOut.node, 1};

	Ref finalRadiance = litPlusEmissive;
	Ref finalAmbient = ambContrib;
	if (options.useFog) {
		const Ref dist = b.call(NodeKind::Vec3Length, {viewDelta});
		const Ref fogOut = b.groupCall("Lotte.Forward.DistanceFog",
				{litPlusEmissive, fogCol, fogDensity, dist});
		finalRadiance = fogOut;
		finalAmbient = b.v3Scale(ambContrib, b.fOneMinus(Ref{fogOut.node, 1}));
	}

	const std::uint32_t outId = b.add(NodeKind::ForwardOutput);
	b.wire(finalRadiance, outId, 0);
	b.wire(opacity, outId, 1);
	b.wire(shadingNormal, outId, 2);
	b.wire(roughness, outId, 3);
	b.wire(finalAmbient, outId, 4);
	b.wire(b.cFloat(0.0f), outId, 5);
	b.wire(ior, outId, 6);
	if (options.alphaMasked) {
		b.wire(Ref{matParams.node, 3}, outId, 7);
	}
	return graph;
}

} // namespace Spirv::Graph::Builtins
