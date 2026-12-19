#pragma once

#include <string>

namespace fc {

// Split into two string literals to stay well below MSVC's 16 KB single-literal limit.
inline constexpr const char* kFluidCursorHLSL_Part1 = R"HLSL(
cbuffer FrameCB : register(b0)
{
    float4 viewportOriginSize; // xy = monitor origin (virtual px), zw = monitor size (px)
    float4 quadBounds;         // xy = min local px, zw = max local px
    float4 headState;          // xy = head local px, z = velocity morph [0..1], w = arrowAngle (rad)
    float4 geomParams;         // x = cursorSizePx, y = trailHeadRadiusPx, z = dpiScale, w = showCursor (0 or 1)
    float4 clickState;         // x = clickScale, y = clickPulse [0..1], zw = clickPos local px
    float4 styleParams;        // x = trailPeakOpacity, y = glowBoost, z = trailCount, w = unused
    float4 shapeState;         // x = prevShape, y = currShape, z = shapeBlend [0..1], w = unused

    float4 arrowFillColor;     // rgba
    float4 arrowRimColor;      // rgba
    float4 arrowShadowColor;   // rgba
    float4 trailCoreColor;     // rgba
    float4 trailEdgeColor;     // rgba

    float4 trailNodes[48];     // xy = local px, z = radius px, w = normalized alpha [0..1]
};

static const float PI = 3.14159265359;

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

float sdRoundedBox(float2 p, float2 b, float r)
{
    float2 q = abs(p) - b + r;
    return min(max(q.x, q.y), 0.0) + length(max(q, 0.0)) - r;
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

// -------------------------------------------------------------------------
// Individual analytical 2D SDF shapes (all in screen-relative coords rel = pix - head)
// -------------------------------------------------------------------------

// 0: OpenAI Skydive inspired rounded stemless dart (with built-in velocity morphing)
float sdArrowShape(float2 rel, float L, float rHead, float angle, float morph)
{
    float ca = cos(angle);
    float sa = sin(angle);
    float2 fwd = float2(ca, sa);
    float2 side = float2(-sa, ca);
    float2 pLocal = float2(dot(rel, fwd), dot(rel, side));

    float mWing   = smoothstep(0.00, 0.62, morph);
    float mLen    = smoothstep(0.14, 0.88, morph);
    float mCorner = smoothstep(0.24, 0.88, morph);

    float baseTipR = L * 0.100;
    float baseW    = L * 0.435;

    float midPulse = sin(saturate(morph) * PI);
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
        dTri = dSeg;
    }
    else
    {
        float2 B = float2(backX, halfW);
        float2 C = float2(backX, -halfW);
        float triRaw = sdTriangle(pLocal, A, B, C) - rCorner;
        float wBlend = smoothstep(0.15, 1.0, halfW);
        dTri = lerp(dSeg, triRaw, wBlend);
    }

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

// 1: Modern rounded pointing hand (hotspot locked at top of index fingertip (0,0))
float sdHandShape(float2 rel, float L)
{
    // Slight natural tilt (-6 deg) gives organic pointer poise while keeping tip dead-on (0,0)
    float ca = 0.99452;
    float sa = -0.10453;
    float2 p = float2(rel.x * ca - rel.y * sa, rel.x * sa + rel.y * ca);

    // Index finger pointing straight up, outer tip flush at y = 0
    float dIndex  = sdSegment(p, float2(0.0, 0.105 * L), float2(0.0, 0.58 * L)) - 0.100 * L;
    // Curled middle, ring, pinky knuckles stepping down gracefully
    float dMiddle = sdSegment(p, float2(0.195 * L, 0.35 * L), float2(0.195 * L, 0.62 * L)) - 0.095 * L;
    float dRing   = sdSegment(p, float2(0.380 * L, 0.40 * L), float2(0.380 * L, 0.65 * L)) - 0.090 * L;
    float dPinky  = sdSegment(p, float2(0.545 * L, 0.48 * L), float2(0.545 * L, 0.70 * L)) - 0.082 * L;

    float dFingers = min(min(dIndex, dMiddle), min(dRing, dPinky));

    // Compact rounded palm connecting fingers cleanly
    float dPalm = sdRoundedBox(p - float2(0.245 * L, 0.74 * L), float2(0.355 * L, 0.215 * L), 0.165 * L);

    // Expressive thumb extending gently up-left from palm side
    float dThumb = sdSegment(p, float2(-0.02 * L, 0.78 * L), float2(-0.23 * L, 0.54 * L)) - 0.095 * L;

    float dBody = smin(dFingers, dPalm, 0.055 * L);
    dBody = smin(dBody, dThumb, 0.065 * L);
    return dBody;
}

// 2: Refined minimalist I-Beam text cursor (hotspot centered at (0,0))
float sdIBeamShape(float2 rel, float L)
{
    float halfH = 0.48 * L;
    float serifW = 0.20 * L;
    float thick = 0.056 * L;

    float dStem = sdSegment(rel, float2(0.0, -halfH), float2(0.0, halfH)) - thick;
    float dTop  = sdSegment(rel, float2(-serifW, -halfH), float2(serifW, -halfH)) - (thick * 0.92);
    float dBot  = sdSegment(rel, float2(-serifW,  halfH), float2(serifW,  halfH)) - (thick * 0.92);

    // Subtle organic fillet where serifs meet vertical stem
    return smin(dStem, min(dTop, dBot), 0.075 * L);
}

// 3..6: Unified rounded double-headed resize arrow along arbitrary axisAngle (hotspot at (0,0))
float sdResizeAxisShape(float2 rel, float L, float axisAngle)
{
    float ca = cos(-axisAngle);
    float sa = sin(-axisAngle);
    float2 p = float2(rel.x * ca - rel.y * sa, rel.x * sa + rel.y * ca);

    // Mirror to +x/+y quadrant for exact 4-way symmetry
    float2 q = float2(abs(p.x), p.y);

    // Sleek central shaft
    float dShaft = sdSegment(q, float2(0.0, 0.0), float2(0.36 * L, 0.0)) - 0.058 * L;

    // Skydive-style rounded arrowhead at both ends
    float tipR = 0.052 * L;
    float2 A = float2(0.50 * L - tipR, 0.0);
    float2 B = float2(0.24 * L,  0.195 * L);
    float2 C = float2(0.24 * L, -0.195 * L);
    float dHead = sdTriangle(q, A, B, C) - tipR;

    return smin(dShaft, dHead, 0.038 * L);
}

// 7: Precision rounded crosshair (hotspot at (0,0))
float sdCrossShape(float2 rel, float L)
{
    float arm = 0.46 * L;
    float r = 0.056 * L;
    float dH = sdSegment(rel, float2(-arm, 0.0), float2(arm, 0.0)) - r;
    float dV = sdSegment(rel, float2(0.0, -arm), float2(0.0, arm)) - r;
    return smin(dH, dV, 0.045 * L);
}

// 8: Four-way rounded move arrows (clean independent arrowheads with open cross arms)
float sdMoveAllShape(float2 rel, float L)
{
    // Evaluate one arm along +x and mirror across x/y and x=y for crisp 4-way symmetry
    float2 q = abs(rel);
    if (q.y > q.x) q = q.yx;

    float dShaft = sdSegment(q, float2(0.0, 0.0), float2(0.42 * L, 0.0)) - 0.052 * L;
    float tipR = 0.042 * L;
    float2 A = float2(0.56 * L - tipR, 0.0);
    float2 B = float2(0.35 * L,  0.145 * L);
    float2 C = float2(0.35 * L, -0.145 * L);
    float dHead = sdTriangle(q, A, B, C) - tipR;

    return smin(dShaft, dHead, 0.030 * L);
}

bool IsResizeShape(int s)
{
    return (s >= 3 && s <= 6);
}

float ResizeAxisAngle(int s)
{
    if (s == 3) return 0.0;           // ResizeH    (0 deg)
    if (s == 4) return PI * 0.5;      // ResizeV    (90 deg)
    if (s == 5) return PI * 0.25;     // ResizeNWSE (45 deg)
    return -PI * 0.25;                // ResizeNESW (-45 deg)
}

// Wrap shortest angular delta between symmetric double-arrow axes (period = PI, not 2*PI!)
float LerpSymmetricAxis(float a, float b, float t)
{
    float d = b - a;
    if (d >  PI * 0.5) d -= PI;
    if (d < -PI * 0.5) d += PI;
    return a + d * t;
}

float EvalSingleShape(int shapeId, float2 rel, float L, float rHead, float arrowAngle, float morph)
{
    if (shapeId == 0) return sdArrowShape(rel, L, rHead, arrowAngle, morph);

    // Compute exact resting SDF for non-arrow shapes, then smoothly contract into
    // circular trail head when velocity morph -> 1
    float dRest = 0.0;
    if (shapeId == 1)      dRest = sdHandShape(rel, L);
    else if (shapeId == 2) dRest = sdIBeamShape(rel, L);
    else if (shapeId >= 3 && shapeId <= 6) dRest = sdResizeAxisShape(rel, L, ResizeAxisAngle(shapeId));
    else if (shapeId == 7) dRest = sdCrossShape(rel, L);
    else                   dRest = sdMoveAllShape(rel, L);

    if (morph <= 0.001) return dRest;

    float midPulse = sin(saturate(morph) * PI);
    float targetHeadR = rHead * (1.0 - 0.14 * midPulse);
    float dBall = length(rel) - targetHeadR;
    float mMelt = smoothstep(0.04, 0.86, morph);
    return lerp(dRest, dBall, mMelt);
}

// Smooth cross-shape SDF evaluation with zero-pop blending & smooth resize axis rotation
float EvalUnifiedCursorSDF(
    float2 rel,
    float L,
    float rHead,
    float arrowAngle,
    float morph,
    int prevShape,
    int currShape,
    float shapeBlend)
{
    if (prevShape == currShape || shapeBlend >= 0.999)
    {
        return EvalSingleShape(currShape, rel, L, rHead, arrowAngle, morph);
    }
    if (shapeBlend <= 0.001)
    {
        return EvalSingleShape(prevShape, rel, L, rHead, arrowAngle, morph);
    }

    // Special silky rotation when transitioning between two resize edge/corner orientations!
    if (IsResizeShape(prevShape) && IsResizeShape(currShape))
    {
        float ang = LerpSymmetricAxis(ResizeAxisAngle(prevShape), ResizeAxisAngle(currShape), shapeBlend);
        float dRot = sdResizeAxisShape(rel, L, ang);
        if (morph <= 0.001) return dRot;
        float midPulse = sin(saturate(morph) * PI);
        float targetHeadR = rHead * (1.0 - 0.14 * midPulse);
        return lerp(dRot, length(rel) - targetHeadR, smoothstep(0.04, 0.86, morph));
    }

    // Subtle visual-center alignment during transition between bottom-heavy shapes (Arrow/Hand)
    // and centered shapes (IBeam/Resize/Cross/Move) so slender shapes stretch out smoothly without thinning
    float2 cPrev = (prevShape == 0) ? float2(0.18 * L, 0.36 * L) : ((prevShape == 1) ? float2(0.14 * L, 0.44 * L) : float2(0.0, 0.0));
    float2 cCurr = (currShape == 0) ? float2(0.18 * L, 0.36 * L) : ((currShape == 1) ? float2(0.14 * L, 0.44 * L) : float2(0.0, 0.0));
    float2 centerShift = (cCurr - cPrev);

    float dPrev = EvalSingleShape(prevShape, rel - centerShift * shapeBlend, L, rHead, arrowAngle, morph);
    float dCurr = EvalSingleShape(currShape, rel + centerShift * (1.0 - shapeBlend), L, rHead, arrowAngle, morph);

    // Delicate surface-tension fill at mid-transition (0 at endpoints) keeps thin shapes like I-Beam cohesive
    float bridgeBoost = 0.032 * L * sin(shapeBlend * PI);
    return lerp(dPrev, dCurr, shapeBlend) - bridgeBoost;
}

)HLSL";

inline constexpr const char* kFluidCursorHLSL_Part2 = R"HLSL(
float4 PSMain(VSOut inp) : SV_TARGET
{
    float2 pix = inp.pixPx;
    float2 head = headState.xy;
    float morph = saturate(headState.z);
    float angle = headState.w;

    float cursorSize = geomParams.x * clickState.x;
    float rHead = geomParams.y;
    float dpi = geomParams.z;
    float showCursor = geomParams.w;

    float trailPeakOpacity = styleParams.x;
    float glowBoost = styleParams.y;
    int trailCount = (int)styleParams.z;

    int prevShape = (int)round(shapeState.x);
    int currShape = (int)round(shapeState.y);
    float shapeBlend = saturate(shapeState.z);

    float ca = cos(angle);
    float sa = sin(angle);
    float2 fwd = float2(ca, sa);

    // How much of the current shape is the canonical Arrow (controls rearward trail inset)
    float prevIsArrow = (prevShape == 0) ? 1.0 : 0.0;
    float currIsArrow = (currShape == 0) ? 1.0 : 0.0;
    float arrowFactor = lerp(prevIsArrow, currIsArrow, shapeBlend);

    // ---------------------------------------------------------
    // 1. Evaluate unified cursor SDF (supports all 9 shapes + smooth transitions!)
    // ---------------------------------------------------------
    float dCursor = 1e6;
    float2 rel = pix - head;
    if (showCursor > 0.5)
    {
        dCursor = EvalUnifiedCursorSDF(
            rel, cursorSize, rHead, angle, morph,
            prevShape, currShape, shapeBlend);
    }

    // ---------------------------------------------------------
    // 2. Evaluate tapered smooth comet trail field
    // ---------------------------------------------------------
    float trailCoreAlpha = 0.0;
    float trailGlowAlpha = 0.0;
    float dTrailNear = 1e6;
    float trailNearAlpha = 0.0;

    float aaTrail = max(0.85, 0.95 * dpi);
    float glowRadius = max(3.6 * dpi, rHead * 1.35);

    float headInset = (showCursor > 0.5)
        ? (1.0 - smoothstep(0.10, 0.65, morph)) * (cursorSize * 0.38) * arrowFactor
        : 0.0;
    float headRadScale = (showCursor > 0.5)
        ? lerp(0.55, 1.0, smoothstep(0.08, 0.58, morph))
        : 1.0;

    if (trailCount >= 2)
    {
        int segCount = min(trailCount - 1, 47);
        [loop]
        for (int i = 0; i < segCount; ++i)
        {
            float4 nA = trailNodes[i];
            float4 nB = trailNodes[i + 1];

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
    float cursorPresence = (showCursor > 0.5) ? (1.0 - smoothstep(0.08, 0.85, morph)) : 0.0;
    float rimPresence    = (showCursor > 0.5) ? (1.0 - smoothstep(0.04, 0.62, morph)) : 0.0;

    float meltStrength = sin(saturate(morph) * PI) * step(0.02, trailNearAlpha);
    float dFused = (showCursor > 0.5 && meltStrength > 0.01 && dTrailNear < 1e5)
        ? smin(dCursor, dTrailNear, meltStrength * rHead * 0.38)
        : dCursor;

    float aaCursor = max(0.62, 0.70 * dpi);
    float cursorCov = (showCursor > 0.5)
        ? (1.0 - smoothstep(-aaCursor * 0.45, aaCursor * 0.85, dFused))
        : 0.0;

    float cursorMeltMask = (showCursor > 0.5) ? (1.0 - smoothstep(0.72, 0.96, morph)) : 0.0;
    float cursorBodyA = cursorCov * lerp(trailPeakOpacity, arrowFillColor.a, cursorPresence) * cursorMeltMask;
    float trailBodyA = trailCoreAlpha * trailPeakOpacity;

    float bodyA = saturate(max(trailBodyA, cursorBodyA));

    // Cohesive subtle directional sheen across all shapes
    float gradT = saturate((rel.y + cursorSize * 0.35) / max(cursorSize * 1.1, 1.0));
    float3 restGradRGB = saturate(lerp(arrowFillColor.rgb * 1.04, arrowFillColor.rgb * 0.91, gradT));
    float colorMix = saturate(cursorCov * cursorPresence);
    float3 bodyRGB = lerp(trailCoreColor.rgb, restGradRGB, colorMix);

    float3 outRGB = float3(0.0, 0.0, 0.0);
    float outA = 0.0;

    // Layer A: Subtle trail outer contrast edge / luminous halo
    float trailHaloA = saturate(trailGlowAlpha * trailEdgeColor.a * (0.38 + glowBoost * 0.85));
    if (trailHaloA > 0.0005)
    {
        outRGB = trailEdgeColor.rgb * trailHaloA;
        outA = trailHaloA;
    }

    // Layer B: Soft offset drop shadow + Skydive micro-aura under resting cursor shape
    if (cursorPresence > 0.005)
    {
        float2 shadowOff = float2(0.0, 1.35 * dpi);
        float dShadow = EvalUnifiedCursorSDF(
            rel - shadowOff, cursorSize, rHead, angle, morph,
            prevShape, currShape, shapeBlend);
        float shadowBlur = 3.1 * dpi;
        float shadowCov = exp(-max(dShadow + 0.35 * dpi, 0.0) / max(shadowBlur * 0.55, 1.0)) *
                          (1.0 - smoothstep(-0.5 * dpi, shadowBlur * 1.5, dShadow));
        float sA = shadowCov * arrowShadowColor.a * cursorPresence;
        if (sA > 0.0005)
        {
            float3 sPremul = arrowShadowColor.rgb * sA;
            outRGB = sPremul + outRGB * (1.0 - sA);
            outA = sA + outA * (1.0 - sA);
        }

        float auraFade = cursorPresence * (0.22 + glowBoost * 0.85);
        if (auraFade > 0.01 && dFused < 8.0 * dpi)
        {
            float auraR = 5.5 * dpi;
            float auraCov = exp(-max(dFused, 0.0) / max(auraR * 0.45, 1.0)) *
                            (1.0 - smoothstep(0.0, auraR, dFused));
            float aA = auraCov * trailEdgeColor.a * auraFade * 0.42;
            if (aA > 0.0005)
            {
                float3 aPremul = trailEdgeColor.rgb * aA;
                outRGB = aPremul + outRGB * (1.0 - aA);
                outA = aA + outA * (1.0 - aA);
            }
        }
    }

    // Layer C: Unified seamless body
    if (bodyA > 0.0005)
    {
        float3 bPremul = bodyRGB * bodyA;
        outRGB = bPremul + outRGB * (1.0 - bodyA);
        outA = bodyA + outA * (1.0 - bodyA);
    }

    // Layer D: Refined contrast rim around resting cursor shape (thin & crisp even on slender I-Beam!)
    if (rimPresence > 0.005)
    {
        float rimWidth = 1.05 * dpi;
        float rimMask = smoothstep(-rimWidth - aaCursor, -rimWidth * 0.32, dCursor) *
                        (1.0 - smoothstep(-aaCursor * 0.30, aaCursor * 0.72, dCursor));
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
        float ringR = lerp(cursorSize * 0.22, cursorSize * 1.15, ease);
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

inline std::string GetFluidCursorHLSL() {
    std::string src(kFluidCursorHLSL_Part1);
    src += kFluidCursorHLSL_Part2;
    return src;
}

} // namespace fc
