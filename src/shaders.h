#pragma once

namespace fc {

// Unified HLSL Vertex & Pixel Shaders (v2 - Seamless Single-Field Liquid Morph):
// - Analytical 2D SDF for OpenAI Skydive-inspired rounded stemless dart (tip locked to hotspot (0,0))
// - Early aerodynamic alignment along travel tangent + seamless liquid fusion into comet ribbon
// - Zero head-bulge, zero double-alpha disc seams, zero self-intersection hot spots
// - Premultiplied BGRA output for native DirectComposition hardware overlay
inline constexpr const char* kFluidCursorHLSL = R"HLSL(
cbuffer FrameCB : register(b0)
{
    float4 viewportOriginSize; // xy = monitor origin (virtual px), zw = monitor size (px)
    float4 quadBounds;         // xy = min local px, zw = max local px
    float4 headState;          // xy = head local px, z = morph [0..1], w = arrowAngle (rad)
    float4 geomParams;         // x = arrowSizePx, y = trailHeadRadiusPx, z = dpiScale, w = showArrow (0 or 1)
    float4 clickState;         // x = clickScale, y = clickPulse [0..1], zw = clickPos local px
    float4 styleParams;        // x = trailPeakOpacity, y = glowBoost, z = trailCount, w = unused

    float4 arrowFillColor;     // rgba
    float4 arrowRimColor;      // rgba
    float4 arrowShadowColor;   // rgba
    float4 trailCoreColor;     // rgba
    float4 trailEdgeColor;     // rgba

    float4 trailNodes[48];     // xy = local px, z = radius px, w = normalized alpha [0..1]
};

struct VSOut
{
    float4 posH  : SV_POSITION;
    float2 pixPx : TEXCOORD0;
};

VSOut VSMain(uint vid : SV_VertexID)
{
    float2 uv = float2((vid & 1u) ? 1.0 : 0.0, (vid & 2u) ? 1.0 : 0.0);
    float2 pix = lerp(quadBounds.xy, quadBounds.zw, uv);

    float2 ndc;
    ndc.x = (pix.x / viewportOriginSize.z) * 2.0 - 1.0;
    ndc.y = 1.0 - (pix.y / viewportOriginSize.w) * 2.0;

    VSOut o;
    o.posH = float4(ndc, 0.0, 1.0);
    o.pixPx = pix;
    return o;
}

float smin(float a, float b, float k)
{
    if (k <= 1e-4) return min(a, b);
    float h = max(k - abs(a - b), 0.0) / k;
    return min(a, b) - h * h * k * 0.25;
}

float smax(float a, float b, float k)
{
    return -smin(-a, -b, k);
}

float sdSegment(float2 p, float2 a, float2 b)
{
    float2 pa = p - a;
    float2 ba = b - a;
    float h = saturate(dot(pa, ba) / max(dot(ba, ba), 1e-6));
    return length(pa - ba * h);
}

float sdTriangle(float2 p, float2 p0, float2 p1, float2 p2)
{
    float2 e0 = p1 - p0;
    float2 e1 = p2 - p1;
    float2 e2 = p0 - p2;

    float2 v0 = p - p0;
    float2 v1 = p - p1;
    float2 v2 = p - p2;

    float2 pq0 = v0 - e0 * saturate(dot(v0, e0) / max(dot(e0, e0), 1e-6));
    float2 pq1 = v1 - e1 * saturate(dot(v1, e1) / max(dot(e1, e1), 1e-6));
    float2 pq2 = v2 - e2 * saturate(dot(v2, e2) / max(dot(e2, e2), 1e-6));

    float crossArea = e0.x * e2.y - e0.y * e2.x;
    float s = (crossArea >= 0.0) ? 1.0 : -1.0;
    float2 d = min(
        min(float2(dot(pq0, pq0), s * (v0.x * e0.y - v0.y * e0.x)),
            float2(dot(pq1, pq1), s * (v1.x * e1.y - v1.y * e1.x))),
        float2(dot(pq2, pq2), s * (v2.x * e2.y - v2.y * e2.x)));

    float inside = (d.y > 0.0) ? -1.0 : 1.0;
    return sqrt(max(d.x, 0.0)) * inside;
}

// Continuous morphing Skydive rounded dart SDF (100% degeneracy-free at all morph values):
// - morph = 0.00 : Crisp Skydive rounded concave-base dart (tip outer surface locked at x = 0)
// - morph = 0.35 : Sleek aerodynamic dart streamlined along travel tangent
// - morph = 0.72 : Slim liquid capsule merging seamlessly into trail width (zero head bulge)
// - morph = 1.00 : Exact circle matching trail head radius
float sdMorphingSkydiveArrow(float2 pLocal, float L, float rHead, float morph)
{
    float mWing   = smoothstep(0.00, 0.62, morph);
    float mLen    = smoothstep(0.14, 0.88, morph);
    float mCorner = smoothstep(0.24, 0.88, morph);

    // Refined Skydive rounded dart proportions
    float baseTipR = L * 0.100;
    float baseW    = L * 0.435;

    // Slight radius compensation during mid-morph so smin fusion never bulges head past rHead
    float midPulse = sin(saturate(morph) * 3.14159265);
    float targetHeadR = rHead * (1.0 - 0.14 * midPulse);
    float rCorner = lerp(baseTipR, targetHeadR, mCorner);

    float ax = lerp(-baseTipR, 0.0, mCorner);
    float backX = lerp(-(L - baseTipR), 0.0, mLen);
    float halfW = lerp(max(baseW - baseTipR, 0.5), 0.0, pow(mWing, 0.75));

    float2 A = float2(ax, 0.0);
    float dSeg = sdSegment(pLocal, A, float2(backX, 0.0)) - rCorner;

    float dTri;
    if (halfW <= 0.15 || abs(ax - backX) <= 0.15)
    {
        // Degeneracy-free exact capsule when wings have tucked in or skeleton has converged
        dTri = dSeg;
    }
    else
    {
        float2 B = float2(backX, halfW);
        float2 C = float2(backX, -halfW);
        float triRaw = sdTriangle(pLocal, A, B, C) - rCorner;
        // C1 smooth handoff to capsule as halfW approaches 0
        float wBlend = smoothstep(0.15, 1.0, halfW);
        dTri = lerp(dSeg, triRaw, wBlend);
    }

    // Iconic Skydive smooth concave rear notch — melts shut early as movement accelerates
    float notchFade = 1.0 - smoothstep(0.0, 0.36, morph);
    if (notchFade > 0.001)
    {
        float notchPush = (1.0 - notchFade) * L * 0.75;
        float2 notchCenter = float2(-(L * 1.18 + notchPush), 0.0);
        float notchR = L * 0.39;
        float dNotch = length(pLocal - notchCenter) - notchR;
        float kNotch = L * 0.09;
        dTri = smax(dTri, -dNotch, kNotch);
    }

    return dTri;
}

float4 PSMain(VSOut inp) : SV_TARGET
{
    float2 pix = inp.pixPx;
    float2 head = headState.xy;
    float morph = saturate(headState.z);
    float angle = headState.w;

    float arrowSize = geomParams.x * clickState.x;
    float rHead = geomParams.y;
    float dpi = geomParams.z;
    float showArrow = geomParams.w;

    float trailPeakOpacity = styleParams.x;
    float glowBoost = styleParams.y;
    int trailCount = (int)styleParams.z;

    float ca = cos(angle);
    float sa = sin(angle);
    float2 fwd = float2(ca, sa);
    float2 side = float2(-sa, ca);

    // ---------------------------------------------------------
    // 1. Compute morphing arrow SDF (when standard arrow is active)
    // ---------------------------------------------------------
    float dArrow = 1e6;
    float2 pLocal = float2(0.0, 0.0);
    if (showArrow > 0.5)
    {
        float2 rel = pix - head;
        pLocal = float2(dot(rel, fwd), dot(rel, side));
        dArrow = sdMorphingSkydiveArrow(pLocal, arrowSize, rHead, morph);
    }

    // ---------------------------------------------------------
    // 2. Compute smooth tapered comet trail field
    //    During early morph (when arrow is still recognizable), gently inset
    //    node 0 slightly rearward along -fwd so no cap bulges ahead of arrow tip!
    // ---------------------------------------------------------
    float trailCoreAlpha = 0.0;
    float trailGlowAlpha = 0.0;
    float dTrailNear = 1e6;
    float trailNearAlpha = 0.0;

    float aaTrail = max(0.85, 0.95 * dpi);
    float glowRadius = max(3.6 * dpi, rHead * 1.35);

    // Subtle rearward head offset while arrow tip is still sharp, vanishing to 0 by morph=0.65
    float headInset = (showArrow > 0.5) ? (1.0 - smoothstep(0.10, 0.65, morph)) * (arrowSize * 0.38) : 0.0;
    // Also scale trail head radius down slightly when arrow is barely starting to move
    float headRadScale = (showArrow > 0.5) ? lerp(0.55, 1.0, smoothstep(0.08, 0.58, morph)) : 1.0;

    if (trailCount >= 2)
    {
        int segCount = min(trailCount - 1, 47);
        [loop]
        for (int i = 0; i < segCount; ++i)
        {
            float4 nA = trailNodes[i];
            float4 nB = trailNodes[i + 1];

            // Blend head inset smoothly over the first 2 nodes so trail emerges organically from inside the arrow body
            if (i == 0 && headInset > 0.01)
            {
                nA.xy -= fwd * headInset;
                nA.z *= headRadScale;
            }
            if (i == 0 && segCount > 1 && headInset > 0.01)
            {
                nB.xy -= fwd * (headInset * 0.35);
            }

            float maxR = max(nA.z, nB.z) + glowRadius + aaTrail;
            float2 segMin = min(nA.xy, nB.xy) - maxR;
            float2 segMax = max(nA.xy, nB.xy) + maxR;

            if (pix.x < segMin.x || pix.x > segMax.x || pix.y < segMin.y || pix.y > segMax.y)
                continue;

            float2 ba = nB.xy - nA.xy;
            float2 pa = pix - nA.xy;
            float h = saturate(dot(pa, ba) / max(dot(ba, ba), 1e-5));

            float rSeg = lerp(nA.z, nB.z, h);
            float aSeg = lerp(nA.w, nB.w, h);
            float dSeg = length(pa - ba * h) - rSeg;

            float cov = 1.0 - smoothstep(-aaTrail * 0.55, aaTrail * 0.95, dSeg);
            trailCoreAlpha = max(trailCoreAlpha, cov * aSeg);

            float gCov = exp(-max(dSeg, 0.0) / max(glowRadius * 0.48, 1.0)) *
                         (1.0 - smoothstep(0.0, glowRadius, dSeg));
            trailGlowAlpha = max(trailGlowAlpha, gCov * aSeg);

            if (i < 5)
            {
                if (dSeg < dTrailNear)
                {
                    dTrailNear = dSeg;
                    trailNearAlpha = aSeg;
                }
            }
        }
    }

    // ---------------------------------------------------------
    // 3. Unified Single-Pass Composition (Zero Seams / Zero Double-Alpha!)
    // ---------------------------------------------------------
    // How much "arrow presence" remains:
    //   morph = 0.00 -> 1.0 (full Skydive arrow)
    //   morph = 0.85 -> 0.0 (100% pure sleek comet trail, arrow completely liquefied!)
    float arrowPresence = (showArrow > 0.5) ? (1.0 - smoothstep(0.08, 0.85, morph)) : 0.0;
    float rimPresence   = (showArrow > 0.5) ? (1.0 - smoothstep(0.04, 0.62, morph)) : 0.0;

    // Liquid smooth-union between the morphing arrow and the emerging trail neck
    // Keep kMelt restrained so smin bridges the neck cleanly without bulging the circular head
    float meltStrength = sin(saturate(morph) * 3.14159265) * step(0.02, trailNearAlpha);
    float dArrowFused = (showArrow > 0.5 && meltStrength > 0.01 && dTrailNear < 1e5)
        ? smin(dArrow, dTrailNear, meltStrength * rHead * 0.38)
        : dArrow;

    float aaArrow = max(0.65, 0.72 * dpi);
    float arrowCov = (showArrow > 0.5)
        ? (1.0 - smoothstep(-aaArrow * 0.45, aaArrow * 0.85, dArrowFused))
        : 0.0;

    // Compute unified body opacity & color cleanly:
    // - Trail contributes trailCoreAlpha * trailPeakOpacity
    // - Morphing arrow contributes arrowCov * lerp(trailPeakOpacity, arrowFillColor.a, arrowPresence)
    // - When fully morphed (morph >= 0.85), arrowPresence == 0 and arrowWeight fades to 0,
    //   leaving ONLY the pure seamless trail field with ZERO circular head seam!
    float arrowMeltMask = (showArrow > 0.5) ? (1.0 - smoothstep(0.72, 0.96, morph)) : 0.0;
    float arrowBodyA = arrowCov * lerp(trailPeakOpacity, arrowFillColor.a, arrowPresence) * arrowMeltMask;
    float trailBodyA = trailCoreAlpha * trailPeakOpacity;

    // Unified body alpha = max of trail and morphing arrow (never double-brightens overlap!)
    float bodyA = saturate(max(trailBodyA, arrowBodyA));

    // Cohesive surface color across arrow and trail
    float gradT = saturate((-pLocal.x) / max(arrowSize, 1.0));
    float3 restGradRGB = saturate(lerp(arrowFillColor.rgb * 1.04, arrowFillColor.rgb * 0.91, gradT));
    // Smooth spatial blend from arrow surface to trail ribbon surface
    float arrowColorMix = saturate(arrowCov * arrowPresence);
    float3 bodyRGB = lerp(trailCoreColor.rgb, restGradRGB, arrowColorMix);

    float3 outRGB = float3(0.0, 0.0, 0.0);
    float outA = 0.0;

    // Layer A: Subtle trail outer contrast edge / luminous mist halo
    float trailHaloA = saturate(trailGlowAlpha * trailEdgeColor.a * (0.38 + glowBoost * 0.85));
    if (trailHaloA > 0.0005)
    {
        outRGB = trailEdgeColor.rgb * trailHaloA;
        outA = trailHaloA;
    }

    // Layer B: Soft offset drop shadow + Skydive micro-aura under resting arrow
    if (arrowPresence > 0.005)
    {
        float2 shadowOff = float2(0.0, 1.35 * dpi);
        float2 relS = (pix - shadowOff) - head;
        float2 pLocalS = float2(dot(relS, fwd), dot(relS, side));
        float dShadow = sdMorphingSkydiveArrow(pLocalS, arrowSize, rHead, morph);
        float shadowBlur = 3.2 * dpi;
        float shadowCov = exp(-max(dShadow + 0.35 * dpi, 0.0) / max(shadowBlur * 0.55, 1.0)) *
                          (1.0 - smoothstep(-0.5 * dpi, shadowBlur * 1.5, dShadow));
        float sA = shadowCov * arrowShadowColor.a * arrowPresence;
        if (sA > 0.0005)
        {
            float3 sPremul = arrowShadowColor.rgb * sA;
            outRGB = sPremul + outRGB * (1.0 - sA);
            outA = sA + outA * (1.0 - sA);
        }

        float auraFade = arrowPresence * (0.22 + glowBoost * 0.85);
        if (auraFade > 0.01 && dArrowFused < 8.0 * dpi)
        {
            float auraR = 5.5 * dpi;
            float auraCov = exp(-max(dArrowFused, 0.0) / max(auraR * 0.45, 1.0)) *
                            (1.0 - smoothstep(0.0, auraR, dArrowFused));
            float aA = auraCov * trailEdgeColor.a * auraFade * 0.42;
            if (aA > 0.0005)
            {
                float3 aPremul = trailEdgeColor.rgb * aA;
                outRGB = aPremul + outRGB * (1.0 - aA);
                outA = aA + outA * (1.0 - aA);
            }
        }
    }

    // Layer C: Unified seamless body (arrow + liquid transition + comet ribbon in ONE clean layer)
    if (bodyA > 0.0005)
    {
        float3 bPremul = bodyRGB * bodyA;
        outRGB = bPremul + outRGB * (1.0 - bodyA);
        outA = bodyA + outA * (1.0 - bodyA);
    }

    // Layer D: Refined contrast rim around resting arrow (dissolves cleanly before full morph)
    if (rimPresence > 0.005)
    {
        float rimWidth = 1.12 * dpi;
        float rimMask = smoothstep(-rimWidth - aaArrow, -rimWidth * 0.32, dArrow) *
                        (1.0 - smoothstep(-aaArrow * 0.30, aaArrow * 0.72, dArrow));
        float rimA = rimMask * arrowRimColor.a * rimPresence;
        if (rimA > 0.0005)
        {
            float3 rPremul = arrowRimColor.rgb * rimA;
            outRGB = rPremul + outRGB * (1.0 - rimA);
            outA = rimA + outA * (1.0 - rimA);
        }
    }

    // Layer E: Subtle Skydive tactile click ripple
    float pulse = clickState.y;
    if (pulse > 0.001 && pulse < 0.999)
    {
        float ease = 1.0 - pow(1.0 - pulse, 3.0);
        float ringR = lerp(arrowSize * 0.22, arrowSize * 1.15, ease);
        float ringDist = abs(length(pix - clickState.zw) - ringR) - (0.75 * dpi);
        float ringCov = 1.0 - smoothstep(-0.6 * dpi, 0.9 * dpi, ringDist);
        float ringA = ringCov * (1.0 - pulse) * (1.0 - pulse) * 0.34;
        if (ringA > 0.0005)
        {
            float3 cPremul = trailCoreColor.rgb * ringA;
            outRGB = cPremul + outRGB * (1.0 - ringA);
            outA = ringA + outA * (1.0 - ringA);
        }
    }

    outA = saturate(outA);
    outRGB = min(max(outRGB, 0.0), outA);
    return float4(outRGB, outA);
}
)HLSL";

} // namespace fc
