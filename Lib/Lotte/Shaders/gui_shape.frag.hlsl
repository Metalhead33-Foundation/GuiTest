struct VsOutput {
    float4 position : SV_Position;
    float2 localPos : TEXCOORD0;
    float4 fillColor : COLOR;
    float4 borderColor : TEXCOORD1;
    float4 shapeParams : TEXCOORD2;
    float4 cornerData : TEXCOORD3;
};

float pickCorner(float2 p, float4 c) {
    // y grows downwards: TL = x<0,y<0; TR = x>=0,y<0; BR = x>=0,y>=0; BL = x<0,y>=0.
    float top = (p.x < 0.0) ? c.x : c.y;
    float bottom = (p.x < 0.0) ? c.w : c.z;
    return (p.y < 0.0) ? top : bottom;
}

float sdRoundedRect(float2 p, float2 halfSize, float radius) {
    float r = clamp(radius, 0.0, min(halfSize.x, halfSize.y));
    float2 q = abs(p) - halfSize + r;
    return length(max(q, float2(0.0, 0.0))) + min(max(q.x, q.y), 0.0) - r;
}

float sdChamferedRect(float2 p, float2 halfSize, float cut) {
    float c = clamp(cut, 0.0, min(halfSize.x, halfSize.y));
    float2 ap = abs(p);
    float boxDist = max(ap.x - halfSize.x, ap.y - halfSize.y);
    if (c <= 0.0) {
        return boxDist;
    }
    float diag = ((ap.x - (halfSize.x - c)) + (ap.y - (halfSize.y - c))) * 0.70710678;
    return max(boxDist, diag);
}

float sdArc(float2 p, float innerR, float outerR, float startAngle, float sweepAngle) {
    const float twoPi = 6.28318530718;
    float r = length(p);
    float radialDist = max(innerR - r, r - outerR);
    float absSweep = abs(sweepAngle);
    if (absSweep >= twoPi - 1.0e-4) {
        return radialDist;
    }
    if (absSweep <= 1.0e-5) {
        return 1.0e6;
    }
    float theta = atan2(p.y, p.x);
    float rel = theta - startAngle;
    if (sweepAngle < 0.0) {
        rel = startAngle - theta;
    }
    rel = rel - twoPi * floor(rel / twoPi);
    float angularDist = 0.0;
    if (rel > absSweep) {
        float distEnd = rel - absSweep;
        float distStart = twoPi - rel;
        angularDist = min(distEnd, distStart) * max(r, 1.0);
    }
    return max(radialDist, angularDist);
}

float4 main(VsOutput input) : SV_Target {
    float2 halfSize = input.shapeParams.xy;
    float borderW = max(input.shapeParams.z, 0.0);
    float shapeType = input.shapeParams.w;

    float dist = 0.0;
    if (shapeType < 0.5) {
        float r = pickCorner(input.localPos, input.cornerData);
        dist = sdRoundedRect(input.localPos, halfSize, r);
    } else if (shapeType < 1.5) {
        float c = pickCorner(input.localPos, input.cornerData);
        dist = sdChamferedRect(input.localPos, halfSize, c);
    } else {
        dist = sdArc(input.localPos,
                     input.cornerData.x, input.cornerData.y,
                     input.cornerData.z, input.cornerData.w);
    }

    float outerCov = saturate(0.5 - dist);
    if (outerCov <= 1.0e-5) {
        return float4(0.0, 0.0, 0.0, 0.0);
    }
    if (borderW <= 1.0e-4 || input.borderColor.a <= 1.0e-4) {
        return float4(input.fillColor.rgb, input.fillColor.a * outerCov);
    }

    float innerCov = saturate(0.5 - (dist + borderW));
    float fillA = input.fillColor.a * innerCov;
    float borderA = input.borderColor.a * outerCov;
    float3 premul = input.fillColor.rgb * fillA + input.borderColor.rgb * borderA * (1.0 - fillA);
    float outAlpha = fillA + borderA * (1.0 - fillA);
    if (outAlpha <= 1.0e-5) {
        return float4(0.0, 0.0, 0.0, 0.0);
    }
    return float4(premul / outAlpha, outAlpha);
}
