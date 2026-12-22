#pragma once

#include <string>

namespace fc {

// Split into string literals to stay below MSVC's 16 KB single-literal limit.
inline constexpr const char* kFluidCursorHLSL_Part1 = R"HLSL(
cbuffer FrameCB : register(b0)
{
    float4 viewportOriginSize; // xy = monitor origin (virtual px), zw = monitor size (px)
    float4 quadCorners01;      // xy = OBB/AABB corner 0 (local px), zw = corner 1 (local px)
    float4 quadCorners23;      // xy = OBB/AABB corner 2 (local px), zw = corner 3 (local px)
    float4 trailBounds;        // xy = trail min local px, zw = trail max local px
    float4 headState;          // xy = head local px, z = velocity morph [0..1], w = arrowAngle (rad)
    float4 geomParams;         // x = cursorSizePx, y = trailHeadRadiusPx, z = dpiScale, w = showCursor (0 or 1)
    float4 clickState;         // x = clickScale, y = clickPulse [0..1], zw = clickPos local px
    float4 styleParams;        // x = trailPeakOpacity, y = glowBoost, z = trailCount, w = masterOpacity [0..1]
    float4 shapeState;         // x = prevShape, y = currShape, z = shapeBlend [0..1], w = curveSpin [-1..1]
    float4 variantParams;      // x = cursorStyle (0..3), y = trailStyle (0..4), z = timeSec, w = speed heat [0..1]

    float4 arrowFillColor;     // rgba
    float4 arrowRimColor;      // rgba
    float4 arrowShadowColor;   // rgba
    float4 trailCoreColor;     // rgba
    float4 trailEdgeColor;     // rgba
    float4 slashParams;        // xy = unit tangent, z = blade intensity

    float4 trailNodes[128];    // xy = local px, z = radius px, w = normalized alpha [0..1]
    float4 sparkSegments[32];  // xy = center, zw = half-length vector
    float4 sparkStyles[32];    // x = radius, y = fading brightness
};

static const float PI = 3.14159265359;

struct VSOut
{
    float4 posH  : SV_POSITION;
    float2 pixPx : TEXCOORD0;
    nointerpolation float3 spark : TEXCOORD1; // half-length, radius, brightness
};

VSOut VSMain(uint vid : SV_VertexID, uint instance : SV_InstanceID)
{
    VSOut o;
    float2 pix;
    if (instance == 0u)
    {
        if (vid == 0u)      pix = quadCorners01.xy;
        else if (vid == 1u) pix = quadCorners01.zw;
        else if (vid == 2u) pix = quadCorners23.xy;
        else                pix = quadCorners23.zw;
        o.pixPx = pix;
        o.spark = 0.0;
    }
    else
    {
        float4 seg = sparkSegments[instance - 1u];
        float2 style = sparkStyles[instance - 1u].xy;
        float halfLen = max(length(seg.zw), 0.001);
        float2 axis = seg.zw / halfLen;
        float2 corner = float2((vid & 1u) ? 1 : -1, (vid & 2u) ? 1 : -1);
        float2 offset = corner * (float2(halfLen, 0) + 3.0 * style.x + 1.0);
        pix = seg.xy + axis * offset.x + float2(-axis.y, axis.x) * offset.y;
        o.pixPx = offset;
        o.spark = float3(halfLen, style);
    }

    float2 ndc;
    ndc.x = (pix.x / viewportOriginSize.z) * 2.0 - 1.0;
    ndc.y = 1.0 - (pix.y / viewportOriginSize.w) * 2.0;

    o.posH = float4(ndc, 0.0, 1.0);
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

// Exact analytical 2D SDF for a rounded circular arc centered at origin
// spinAngle = orientation of arc center, halfAperture = half angular span in radians
float sdArcRing(float2 p, float spinAngle, float halfAperture, float radius, float thick)
{
    float ca = cos(-spinAngle);
    float sa = sin(-spinAngle);
    float2 q = float2(p.x * ca - p.y * sa, p.x * sa + p.y * ca);
    q.y = abs(q.y);
    float2 sc = float2(cos(halfAperture), sin(halfAperture));
    float d = (sc.y * q.x > sc.x * q.y)
        ? length(q - sc * radius)
        : abs(length(q) - radius);
    return d - thick;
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
)HLSL";

inline constexpr const char* kGrabHLSL = R"HLSL(
// 11/12: keep the hotspot in the palm. Curl each finger toward its
// knuckle instead of cross-fading two silhouettes with different lengths.
float sdGrabShape(float2 rel, float L, float grip)
{
    float2 p = rel / max(L, 1.0);
    float palm = sdRoundedBox(p - float2(0.025, 0.110), float2(0.330, 0.260), 0.205);
    float index = sdSegment(p, float2(-0.222, 0.012),
                            lerp(float2(-0.337, -0.448), float2(-0.234, -0.224), grip)) - 0.084;
    float middle = sdSegment(p, float2(-0.057, -0.030),
                             lerp(float2(-0.105, -0.556), float2(-0.063, -0.267), grip)) - 0.086;
    float ring = sdSegment(p, float2(0.106, -0.025),
                           lerp(float2(0.132, -0.485), float2(0.106, -0.236), grip)) - 0.081;
    float little = sdSegment(p, float2(0.252, 0.051),
                             lerp(float2(0.360, -0.321), float2(0.260, -0.187), grip)) - 0.074;
    float fingers = min(min(index, middle), min(ring, little));
    float hand = smin(palm, fingers, 0.058);
    // Fold the thumb behind the fingers before the knuckles close.
    // Both ends finish inside the palm, with no exposed thumb seam.
    float tuck = smoothstep(0.08, 0.93, grip);
    float2 thumbTip = lerp(float2(-0.523, -0.123), float2(-0.102, 0.032), tuck);
    float2 thumbBase = float2(-0.175, 0.219);
    float thumb = sdSegment(p, thumbBase, thumbTip) - 0.095;
    hand = smin(hand, thumb, 0.078);

    float curl = smoothstep(0.30, 1.0, grip);
    float groove1 = length(float2(p.x + 0.149, max(0.0, p.y + 0.142)));
    float groove2 = length(float2(p.x - 0.023, max(0.0, p.y + 0.161)));
    float groove3 = length(float2(p.x - 0.183, max(0.0, p.y + 0.109)));
    hand = max(hand, 0.008 - min(groove1, min(groove2, groove3)) - 0.125 * (1.0 - curl));
    return hand * L;
}
)HLSL";

inline constexpr const char* kFluidCursorHLSL_Part2 = R"HLSL(
// -------------------------------------------------------------------------
// Individual analytical 2D SDF shapes (all in screen-relative coords rel = pix - head)
// -------------------------------------------------------------------------

// 0a: OpenAI Skydive inspired rounded stemless dart (bevel-centroid morph)
float sdSkydiveDart(float2 rel, float L, float rHead, float angle, float morph, float curveSpin)
{
    float ca = cos(angle);
    float sa = sin(angle);
    float2 fwd = float2(ca, sa);
    float2 side = float2(-sa, ca);
    float2 pLocal = float2(dot(rel, fwd), dot(rel, side));

    float mWing   = smoothstep(0.06, 0.80, morph);
    float mLen    = smoothstep(0.08, 0.88, morph);
    float mCorner = smoothstep(0.18, 0.88, morph);
    float mMerge  = smoothstep(0.32, 0.96, morph);

    float baseTipR = L * 0.100;
    float baseW    = L * 0.435;

    float midPulse = sin(saturate(morph) * PI);
    float targetHeadR = rHead * (1.0 - 0.12 * midPulse);
    float rCorner = lerp(baseTipR, targetHeadR, mCorner);

    float pivotX = lerp(-L * 0.40, 0.0, mMerge);
    float ax     = lerp(-baseTipR, pivotX, mLen);
    float backX  = lerp(-(L - baseTipR), pivotX, mLen);
    float halfW  = lerp(max(baseW - baseTipR, 0.5), 0.0, pow(mWing, 0.85));

    float asym = clamp(curveSpin, -1.0, 1.0) * midPulse * 0.18;
    float halfWPos = max(halfW * (1.0 + asym), 0.0);
    float halfWNeg = max(halfW * (1.0 - asym), 0.0);
    float backXPos = backX + asym * L * 0.08;
    float backXNeg = backX - asym * L * 0.08;

    float2 A = float2(ax, 0.0);
    float dSeg = sdSegment(pLocal, A, float2(backX, 0.0)) - rCorner;

    float dTri;
    if (halfW <= 0.15 || abs(ax - backX) <= 0.15)
    {
        dTri = dSeg;
    }
    else
    {
        float2 B = float2(backXPos, halfWPos);
        float2 C = float2(backXNeg, -halfWNeg);
        float triRaw = sdTriangle(pLocal, A, B, C) - rCorner;
        float wBlend = smoothstep(0.15, 1.0, halfW);
        dTri = lerp(dSeg, triRaw, wBlend);
    }

    float notchFade = 1.0 - smoothstep(0.05, 0.52, morph);
    if (notchFade > 0.001)
    {
        float notchPush = (1.0 - notchFade) * L * 0.72;
        float2 notchCenter = float2(-(L * 1.18 + notchPush), 0.0);
        float notchR = L * 0.39;
        float dNotch = length(pLocal - notchCenter) - notchR;
        float kNotch = L * 0.09;
        dTri = smax(dTri, -dNotch, kNotch);
    }

    return dTri;
}

// 0b: Classic modern pointed arrow with refined short stem
float sdClassicArrow(float2 rel, float L, float rHead, float angle, float morph, float curveSpin)
{
    float ca = cos(angle);
    float sa = sin(angle);
    float2 fwd = float2(ca, sa);
    float2 side = float2(-sa, ca);
    float2 pLocal = float2(dot(rel, fwd), dot(rel, side));

    float mWing   = smoothstep(0.06, 0.78, morph);
    float mLen    = smoothstep(0.08, 0.88, morph);
    float mCorner = smoothstep(0.18, 0.88, morph);
    float mMerge  = smoothstep(0.32, 0.96, morph);

    float baseTipR = L * 0.055;
    float headLen  = L * 0.82;
    float baseW    = L * 0.385;

    float midPulse = sin(saturate(morph) * PI);
    float targetHeadR = rHead * (1.0 - 0.12 * midPulse);
    float rCorner = lerp(baseTipR, targetHeadR, mCorner);

    float pivotX = lerp(-L * 0.38, 0.0, mMerge);
    float ax     = lerp(-baseTipR, pivotX, mLen);
    float backX  = lerp(-(headLen - baseTipR), pivotX, mLen);
    float halfW  = lerp(max(baseW - baseTipR, 0.5), 0.0, pow(mWing, 0.85));
    float asym = clamp(curveSpin, -1.0, 1.0) * midPulse * 0.15;

    float dSeg = sdSegment(pLocal, float2(ax, 0.0), float2(backX, 0.0)) - rCorner;
    float dTri = dSeg;
    if (halfW > 0.15 && abs(ax - backX) > 0.15)
    {
        float2 A = float2(ax, 0.0);
        float2 B = float2(backX, max(halfW * (1.0 + asym), 0.0));
        float2 C = float2(backX, -max(halfW * (1.0 - asym), 0.0));
        float triRaw = sdTriangle(pLocal, A, B, C) - rCorner;
        dTri = lerp(dSeg, triRaw, smoothstep(0.15, 1.0, halfW));
    }

    float stemVis = 1.0 - smoothstep(0.04, 0.54, morph);
    if (stemVis > 0.01)
    {
        float stemEnd = lerp(backX, -(L * 1.12), stemVis);
        float stemR = L * 0.088 * stemVis;
        float dStem = sdSegment(pLocal, float2(backX * 0.78, 0.0), float2(stemEnd, 0.0)) - stemR;
        dTri = smin(dTri, dStem, 0.045 * L * stemVis);
    }

    return dTri;
}

// 0c: osu! inspired luminous precision ring + center dot
float sdOsuCursor(float2 rel, float L, float rHead, float morph)
{
    float dist = length(rel);
    float ringR = L * 0.40;
    float ringT = L * 0.078;
    float dRing = abs(dist - ringR) - ringT;
    float dDot  = dist - (L * 0.105);
    float dRest = min(dRing, dDot);

    if (morph <= 0.001) return dRest;
    float midPulse = sin(saturate(morph) * PI);
    float targetHeadR = rHead * (1.0 - 0.12 * midPulse);
    float dBall = dist - targetHeadR;
    return lerp(dRest, dBall, smoothstep(0.06, 0.82, morph));
}

// 0d: Minimalist floating orb
float sdDotCursor(float2 rel, float L, float rHead, float angle, float morph)
{
    float ca = cos(angle);
    float sa = sin(angle);
    float2 fwd = float2(ca, sa);
    float2 side = float2(-sa, ca);
    float2 pLocal = float2(dot(rel, fwd), dot(rel, side));

    float restR = L * 0.26;
    float midPulse = sin(saturate(morph) * PI);
    float rCur = lerp(restR, rHead * (1.0 - 0.10 * midPulse), smoothstep(0.05, 0.85, morph));
    float stretch = midPulse * L * 0.24;
    return sdSegment(pLocal, float2(0.0, 0.0), float2(-stretch, 0.0)) - rCur;
}

float sdArrowShape(float2 rel, float L, float rHead, float angle, float morph, float curveSpin, int cursorStyle)
{
    [branch]
    switch (cursorStyle)
    {
    case 1:  return sdClassicArrow(rel, L, rHead, angle, morph, curveSpin);
    case 2:  return sdOsuCursor(rel, L, rHead, morph);
    case 3:  return sdDotCursor(rel, L, rHead, angle, morph);
    default: return sdSkydiveDart(rel, L, rHead, angle, morph, curveSpin);
    }
}

// 1: Modern rounded pointing hand
float sdHandShape(float2 rel, float L)
{
    float ca = 0.99452;
    float sa = -0.10453;
    float2 p = float2(rel.x * ca - rel.y * sa, rel.x * sa + rel.y * ca);

    float dIndex  = sdSegment(p, float2(0.0, 0.105 * L), float2(0.0, 0.58 * L)) - 0.100 * L;
    float dMiddle = sdSegment(p, float2(0.195 * L, 0.35 * L), float2(0.195 * L, 0.62 * L)) - 0.095 * L;
    float dRing   = sdSegment(p, float2(0.380 * L, 0.40 * L), float2(0.380 * L, 0.65 * L)) - 0.090 * L;
    float dPinky  = sdSegment(p, float2(0.545 * L, 0.48 * L), float2(0.545 * L, 0.70 * L)) - 0.082 * L;

    float dFingers = min(min(dIndex, dMiddle), min(dRing, dPinky));
    float dPalm = sdRoundedBox(p - float2(0.245 * L, 0.74 * L), float2(0.355 * L, 0.215 * L), 0.165 * L);
    float dThumb = sdSegment(p, float2(-0.02 * L, 0.78 * L), float2(-0.23 * L, 0.54 * L)) - 0.095 * L;

    float dBody = smin(dFingers, dPalm, 0.055 * L);
    dBody = smin(dBody, dThumb, 0.065 * L);
    return dBody;
}

// 2: Retract the serifs, then shorten and thicken the stem at the text hotspot.
// At full speed all three capsules coincide with the trail head.
float sdIBeamShape(float2 rel, float L, float rHead, float morph)
{
    float close = smoothstep(0.0, 0.96, morph);
    float halfH = 0.48 * L * (1.0 - close);
    float serifW = 0.20 * L * (1.0 - smoothstep(0.0, 0.68, morph));
    float thick = lerp(0.056 * L, rHead, smoothstep(0.12, 0.96, morph));

    float dStem = sdSegment(rel, float2(0.0, -halfH), float2(0.0, halfH)) - thick;
    float dTop  = sdSegment(rel, float2(-serifW, -halfH), float2(serifW, -halfH)) - (thick * 0.92);
    float dBot  = sdSegment(rel, float2(-serifW,  halfH), float2(serifW,  halfH)) - (thick * 0.92);

    return smin(dStem, min(dTop, dBot), 0.075 * L * (1.0 - close));
}

// 3..6: Unified rounded double-headed resize arrow along arbitrary axisAngle
float sdResizeAxisShape(float2 rel, float L, float axisAngle)
{
    float ca = cos(-axisAngle);
    float sa = sin(-axisAngle);
    float2 p = float2(rel.x * ca - rel.y * sa, rel.x * sa + rel.y * ca);
    float2 q = float2(abs(p.x), p.y);

    float dShaft = sdSegment(q, float2(0.0, 0.0), float2(0.36 * L, 0.0)) - 0.058 * L;
    float tipR = 0.052 * L;
    float2 A = float2(0.50 * L - tipR, 0.0);
    float2 B = float2(0.24 * L,  0.195 * L);
    float2 C = float2(0.24 * L, -0.195 * L);
    float dHead = sdTriangle(q, A, B, C) - tipR;

    return smin(dShaft, dHead, 0.038 * L);
}

// 7: Precision rounded crosshair
float sdCrossShape(float2 rel, float L)
{
    float arm = 0.46 * L;
    float r = 0.056 * L;
    float dH = sdSegment(rel, float2(-arm, 0.0), float2(arm, 0.0)) - r;
    float dV = sdSegment(rel, float2(0.0, -arm), float2(0.0, arm)) - r;
    return smin(dH, dV, 0.045 * L);
}

// 8: Four-way rounded move arrows
float sdMoveAllShape(float2 rel, float L)
{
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

// 9: AppStarting (arrow + sleek orbiting liquid spinner arc beside lower-right)
float sdAppStartingShape(float2 rel, float L, float rHead, float angle, float morph, float curveSpin, int cursorStyle, float timeSec)
{
    float dArrow = sdArrowShape(rel, L, rHead, angle, morph, curveSpin, cursorStyle);
    float spinVis = 1.0 - smoothstep(0.10, 0.65, morph);
    if (spinVis <= 0.01) return dArrow;

    float2 spinCenter = (cursorStyle >= 2) ? float2(0.58 * L, 0.50 * L) : float2(0.78 * L, 0.56 * L);
    float spinA = timeSec * 5.4;
    float halfSpan = 1.35 + 0.45 * sin(timeSec * 2.6);
    float dSpin = sdArcRing(rel - spinCenter, spinA, halfSpan, 0.21 * L * spinVis, 0.048 * L * spinVis);
    return min(dArrow, dSpin);
}

// 10: Wait (smooth rotating luminous liquid crescent ring centered at hotspot)
float sdWaitShape(float2 rel, float L, float timeSec)
{
    float spinA = timeSec * 5.0;
    float halfSpan = 1.35 + 0.55 * sin(timeSec * 2.5);
    float dArc1 = sdArcRing(rel, spinA, halfSpan, 0.36 * L, 0.068 * L);
    float dDot  = length(rel) - 0.075 * L;
    return min(dArc1, dDot);
}

bool IsResizeShape(int s)
{
    return (s >= 3 && s <= 6);
}

float ResizeAxisAngle(int s)
{
    if (s == 3) return 0.0;
    if (s == 4) return PI * 0.5;
    if (s == 5) return PI * 0.25;
    return -PI * 0.25;
}

float LerpSymmetricAxis(float a, float b, float t)
{
    float d = b - a;
    if (d >  PI * 0.5) d -= PI;
    if (d < -PI * 0.5) d += PI;
    return a + d * t;
}

float EvalSingleShape(int shapeId, float2 rel, float L, float rHead, float arrowAngle, float morph, float curveSpin, int cursorStyle, float timeSec, float grip)
{
    [branch]
    if (shapeId == 0)
    {
        return sdArrowShape(rel, L, rHead, arrowAngle, morph, curveSpin, cursorStyle);
    }
    [branch]
    if (shapeId == 9)
    {
        return sdAppStartingShape(rel, L, rHead, arrowAngle, morph, curveSpin, cursorStyle, timeSec);
    }

    [branch]
    if (shapeId == 2)
    {
        return sdIBeamShape(rel, L, rHead, morph);
    }

    float dRest = 1e6;
    [branch]
    switch (shapeId)
    {
    case 1:  dRest = sdHandShape(rel, L); break;
    case 3:
    case 4:
    case 5:
    case 6:  dRest = sdResizeAxisShape(rel, L, ResizeAxisAngle(shapeId)); break;
    case 7:  dRest = sdCrossShape(rel, L); break;
    case 8:  dRest = sdMoveAllShape(rel, L); break;
    case 11:
    case 12: dRest = sdGrabShape(rel, L, grip); break;
    default: dRest = sdWaitShape(rel, L, timeSec); break;
    }

    [branch]
    if (morph <= 0.001) return dRest;

    float midPulse = sin(saturate(morph) * PI);
    float targetHeadR = rHead * (1.0 - 0.14 * midPulse);
    float dBall = length(rel) - targetHeadR;
    float mMelt = smoothstep(0.04, 0.86, morph);
    return lerp(dRest, dBall, mMelt);
}

float EvalUnifiedCursorSDF(
    float2 rel,
    float L,
    float rHead,
    float arrowAngle,
    float morph,
    int prevShape,
    int currShape,
    float shapeBlend,
    float curveSpin,
    int cursorStyle,
    float timeSec)
{
    [branch]
    if (prevShape != currShape && shapeBlend > 0.001 && shapeBlend < 0.999 &&
        IsResizeShape(prevShape) && IsResizeShape(currShape))
    {
        float ang = LerpSymmetricAxis(ResizeAxisAngle(prevShape), ResizeAxisAngle(currShape), shapeBlend);
        float dRot = sdResizeAxisShape(rel, L, ang);
        if (morph <= 0.001) return dRot;
        float midPulse = sin(saturate(morph) * PI);
        float targetHeadR = rHead * (1.0 - 0.14 * midPulse);
        return lerp(dRot, length(rel) - targetHeadR, smoothstep(0.04, 0.86, morph));
    }

    float grip = (prevShape == 12 || currShape == 12) ? 1.0 : 0.0;
    if ((prevShape == 11 && currShape == 12) || (prevShape == 12 && currShape == 11))
    {
        grip = lerp(prevShape - 11.0, currShape - 11.0, shapeBlend);
        prevShape = currShape; // Single parametric hand for both directions.
    }
    bool doBlend = (prevShape != currShape) && (shapeBlend > 0.001) && (shapeBlend < 0.999);
    int singleId = (shapeBlend <= 0.001) ? prevShape : currShape;

    float arrowCenterOff = (cursorStyle >= 2) ? 0.0 : 1.0;
    float2 cPrev = (prevShape == 0 || prevShape == 9) ? float2(0.18 * L, 0.36 * L) * arrowCenterOff
                                                      : ((prevShape == 1) ? float2(0.14 * L, 0.44 * L) : float2(0.0, 0.0));
    float2 cCurr = (currShape == 0 || currShape == 9) ? float2(0.18 * L, 0.36 * L) * arrowCenterOff
                                                      : ((currShape == 1) ? float2(0.14 * L, 0.44 * L) : float2(0.0, 0.0));
    float shapePresence = 1.0 - smoothstep(0.10, 0.86, morph);
    float2 centerShift = (cCurr - cPrev) * shapePresence;

    int passCount = doBlend ? 2 : 1;
    float dRes[2] = { 1e6, 1e6 };
    [loop]
    for (int k = 0; k < passCount; ++k)
    {
        int sid = doBlend ? ((k == 0) ? prevShape : currShape) : singleId;
        float2 pEval = rel;
        if (doBlend)
        {
            pEval = (k == 0) ? (rel - centerShift * shapeBlend) : (rel + centerShift * (1.0 - shapeBlend));
        }
        dRes[k] = EvalSingleShape(sid, pEval, L, rHead, arrowAngle, morph, curveSpin, cursorStyle, timeSec, grip);
    }

    if (!doBlend) return dRes[0];
    float bridgeBoost = 0.032 * L * sin(shapeBlend * PI) * shapePresence;
    return lerp(dRes[0], dRes[1], shapeBlend) - bridgeBoost;
}
)HLSL";

inline constexpr const char* kSlashHLSL = R"HLSL(
float BladeCoverage(float distancePx, float radius, float alpha, float dpi)
{
    // Soft center and feathered shoulders follow the local trail width. Keep a
    // subpixel floor only at the thin end of the taper.
    float width = max(0.42 * dpi, radius * lerp(0.32, 0.97, slashParams.z));
    float profile = 1.0 - smoothstep(0.0, width + 0.35, distancePx);
    return profile * sqrt(saturate(alpha));
}

// Round the leading edge inside the cursor. Only the trailing half stretches
// along the tangent, merging back into the curved spline's highlight.
float4 SlashLight(float2 rel, float blade, float radius, float dpi)
{
    float2 axis = slashParams.xy;
    float along = dot(rel, axis);
    float across = dot(rel, float2(-axis.y, axis.x));
    float scale = min(radius, 7.0 * dpi);
    float2 q = float2(along / (along < 0.0 ? 1.85 : 0.84), across / 0.63) / scale;
    float d2 = dot(q, q);
    float highlight = 1.0 - smoothstep(0.0, 1.0, d2);
    float glow = 1.0 - smoothstep(0.0, 2.2, d2);
    float core = max(blade, highlight);
    float a = (0.86 * core + 0.14 * glow) * slashParams.z;
    float3 rgb = lerp(trailCoreColor.rgb, float3(1,1,1), 0.30 + 0.65 * core);
    return float4(rgb * a, a);
}
)HLSL";

inline constexpr const char* kFluidCursorHLSL_Part3 = R"HLSL(
float4 PSMain(VSOut inp) : SV_TARGET
{
    float masterOpacity = saturate(styleParams.w);
    if (masterOpacity <= 0.002)
    {
        return float4(0.0, 0.0, 0.0, 0.0);
    }

    // Instance zero draws the cursor and trail. Each spark shades only its own
    // small quad, with no particle loop in the full ribbon's pixel shader.
    [branch]
    if (inp.spark.x > 0.0)
    {
        float2 q = inp.pixPx;
        float radius = inp.spark.y;
        // Soft asymmetric dashes with a rounded highlight and a feathered wake.
        float2 axes = float2(inp.spark.x + radius, radius + 0.45);
        q.x += 0.18 * inp.spark.x;
        q.x *= q.x < 0.0 ? 1.08 : 0.94;
        float2 uv = q / axes;
        float core = 1.0 - smoothstep(0.0, 1.0, dot(uv, uv));
        float2 haloUV = q / (axes + 1.7 * radius);
        float halo = 1.0 - smoothstep(0.0, 1.0, dot(haloUV, haloUV));
        float alpha = (0.74 * core + 0.26 * halo) * inp.spark.z * masterOpacity;
        float3 tint = lerp(trailEdgeColor.rgb, trailCoreColor.rgb, 0.48);
        float3 rgb = lerp(tint, float3(1,1,1), 0.28 + 0.65 * core);
        return float4(rgb * alpha, alpha);
    }

    float2 pix = inp.pixPx;
    float2 head = headState.xy;
    float morph = saturate(headState.z);
    float angle = headState.w;

    float cursorSize = geomParams.x * clickState.x;
    float rHead = geomParams.y;
    float dpi = geomParams.z;
    float showCursor = geomParams.w;

    float heat = variantParams.w;
    float trailPeakOpacity = lerp(styleParams.x, 1.0, 0.82 * heat);
    float glowBoost = styleParams.y;
    int trailCount = (int)styleParams.z;

    int prevShape = (int)round(shapeState.x);
    int currShape = (int)round(shapeState.y);
    float shapeBlend = saturate(shapeState.z);
    float curveSpin = shapeState.w;

    int cursorStyle = (int)round(variantParams.x);
    int trailStyle  = (int)round(variantParams.y);
    float timeSec   = variantParams.z;

    float ca = cos(angle);
    float sa = sin(angle);
    float2 fwd = float2(ca, sa);

    float arrowCenterStyle = (cursorStyle >= 2) ? 0.0 : 1.0;
    float prevIsArrow = (prevShape == 0 || prevShape == 9) ? arrowCenterStyle : 0.0;
    float currIsArrow = (currShape == 0 || currShape == 9) ? arrowCenterStyle : 0.0;
    float arrowFactor = lerp(prevIsArrow, currIsArrow, shapeBlend);
    float textFactor = lerp(prevShape == 2 ? 1.0 : 0.0, currShape == 2 ? 1.0 : 0.0, shapeBlend);

    // ---------------------------------------------------------
    // 1. Evaluate unified cursor SDF + offset shadow SDF in a single [loop]
    // ---------------------------------------------------------
    float dCursor = 1e6;
    float dShadow = 1e6;
    float2 rel = pix - head;
    float maxCursorR = cursorSize * 1.55 + 10.0 * dpi;
    bool nearHead = (showCursor > 0.5) && (dot(rel, rel) <= maxCursorR * maxCursorR);
    float cursorPresence = nearHead ? (1.0 - smoothstep(0.08, 0.85 + 0.14 * textFactor, morph)) : 0.0;
    float rimPresence    = nearHead ? (1.0 - smoothstep(0.04, 0.62 + 0.32 * textFactor, morph)) : 0.0;

    [branch]
    if (nearHead)
    {
        float2 shadowOff = float2(0.0, 1.35 * dpi);
        int evalPasses = (cursorPresence > 0.005) ? 2 : 1;
        float sdfOut[2] = { 1e6, 1e6 };
        [loop]
        for (int p = 0; p < evalPasses; ++p)
        {
            float2 pRel = (p == 0) ? rel : (rel - shadowOff);
            sdfOut[p] = EvalUnifiedCursorSDF(
                pRel, cursorSize, rHead, angle, morph,
                prevShape, currShape, shapeBlend, curveSpin, cursorStyle, timeSec);
        }
        dCursor = sdfOut[0];
        dShadow = sdfOut[1];
    }

    // ---------------------------------------------------------
    // 2. Evaluate tapered comet / neon / osu beads / fluid vortex trail field
    // ---------------------------------------------------------
    float trailCoreAlpha = 0.0;
    // Zero on the centerline, one at the edge, independent of DPI and taper.
    float crossTrail = 1.0;
    float trailGlowAlpha = 0.0;
    float dTrailNear = 1e6;
    float trailNearAlpha = 0.0;
    float fluidPhase = 0.0;
    float blade = 0.0;

    float aaTrail = max(0.85, 0.95 * dpi);
    float glowScale = (trailStyle == 1) ? 2.15 : ((trailStyle == 4) ? 2.35 : ((trailStyle == 3) ? 0.85 : 1.35));
    float glowRadius = max(3.6 * dpi, rHead * glowScale);

    float headInset = (showCursor > 0.5)
        ? (1.0 - smoothstep(0.24, 0.86, morph)) * (cursorSize * 0.40) * arrowFactor
        : 0.0;
    if (trailCount >= 2 && headInset > 0.01)
    {
        float totalChord = length(trailNodes[0].xy - trailNodes[min(trailCount - 1, 127)].xy);
        headInset = min(headInset, totalChord * 0.38);
    }
    float headRadScale = (showCursor > 0.5)
        ? lerp(0.58, 1.0, smoothstep(0.10, 0.65, morph))
        : 1.0;

    bool inTrailBox = (trailCount >= 2) &&
                      (pix.x >= trailBounds.x && pix.x <= trailBounds.z &&
                       pix.y >= trailBounds.y && pix.y <= trailBounds.w);

    [branch]
    if (inTrailBox)
    {
        [branch]
        if (trailStyle == 2)
        {
            // Style 2: osu! cursor-trail glowing orb beads along spline
            int nBeads = min(trailCount, 128);
            [loop]
            for (int i = 0; i < nBeads; ++i)
            {
                float4 nd = trailNodes[i];
                if (slashParams.z > 0.0 && i + 1 < nBeads)
                {
                    float spine = sdSegment(pix, nd.xy, trailNodes[i + 1].xy);
                    blade = max(blade, BladeCoverage(spine, nd.z * 0.65, nd.w, dpi));
                }
                float beadR = nd.z * 1.05;
                float2 dp = pix - nd.xy;
                float maxR = beadR + glowRadius + aaTrail;
                if (abs(dp.x) > maxR || abs(dp.y) > maxR) continue;

                float dBead = length(dp) - beadR;
                crossTrail = min(crossTrail, (dBead + beadR) / max(beadR, 0.5));
                float cov = 1.0 - smoothstep(-aaTrail * 0.5, aaTrail * 1.1, dBead);
                trailCoreAlpha = max(trailCoreAlpha, cov * nd.w);

                float gCov = exp(-max(dBead, 0.0) / max(glowRadius * 0.52, 1.0)) *
                             (1.0 - smoothstep(0.0, glowRadius, dBead));
                trailGlowAlpha = max(trailGlowAlpha, gCov * nd.w);

                if (i < 3 && dBead < dTrailNear)
                {
                    dTrailNear = dBead;
                    trailNearAlpha = nd.w;
                }
            }
        }
        else
        {
            // Styles 0 (Comet), 1 (Neon), 3 (Minimal), 4 (Fluid Iridescent Vortex)
            int segCount = min(trailCount - 1, 127);
            float invSeg = 1.0 / max((float)segCount, 1.0);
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

                float fluidPad = (trailStyle == 4) ? (rHead * 0.45) : 0.0;
                float maxR = max(nA.z, nB.z) + glowRadius + aaTrail + fluidPad;
                float2 segMin = min(nA.xy, nB.xy) - maxR;
                float2 segMax = max(nA.xy, nB.xy) + maxR;

                if (pix.x < segMin.x || pix.x > segMax.x || pix.y < segMin.y || pix.y > segMax.y)
                    continue;

                float2 ba = nB.xy - nA.xy;
                float2 pa = pix - nA.xy;
                float baLenSq = max(dot(ba, ba), 1e-5);
                float h = saturate(dot(pa, ba) / baLenSq);

                float rSeg = lerp(nA.z, nB.z, h);
                float aSeg = lerp(nA.w, nB.w, h);
                float2 perpVec = pa - ba * h;
                float dRaw = length(perpVec);
                if (slashParams.z > 0.0)
                    blade = max(blade, BladeCoverage(dRaw, rSeg, aSeg, dpi));

                if (trailStyle == 4)
                {
                    // Analytical fluid curl-ripple along ribbon + iridescent phase
                    float sArc = ((float)i + h) * invSeg;
                    float wave = sin(sArc * 16.0 - timeSec * 7.5 + dRaw * 0.14 / max(dpi, 0.5));
                    rSeg *= (1.0 + 0.24 * wave * (1.0 - sArc * 0.35));
                    float candidateCov = (1.0 - smoothstep(-aaTrail * 0.55, aaTrail * 0.95, dRaw - rSeg)) * aSeg;
                    if (candidateCov >= trailCoreAlpha)
                    {
                        fluidPhase = sArc * 5.2 - timeSec * 2.8 + wave * 0.65;
                    }
                }

                float dSeg = dRaw - rSeg;
                crossTrail = min(crossTrail, dRaw / max(rSeg, 0.5));
                float cov = 1.0 - smoothstep(-aaTrail * 0.55, aaTrail * 0.95, dSeg);
                trailCoreAlpha = max(trailCoreAlpha, cov * aSeg);

                float gCov = exp(-max(dSeg, 0.0) / max(glowRadius * 0.48, 1.0)) *
                             (1.0 - smoothstep(0.0, glowRadius, dSeg));
                trailGlowAlpha = max(trailGlowAlpha, gCov * aSeg);

                if (i < 5 && dSeg < dTrailNear)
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
    // A barely visible trail must not instantly replace a thin stem with a full-width disk.
    float dFused = dCursor;
    if (nearHead && trailStyle != 2 && trailNearAlpha > 0.0)
    {
        float joined = smin(dCursor, dTrailNear, sin(morph * PI) * rHead * 0.38);
        float joinWeight = smoothstep(0.0, 0.65, trailNearAlpha) * (1.0 - textFactor) * cursorPresence;
        dFused = lerp(dCursor, joined, joinWeight);
    }

    float aaCursor = max(0.62, 0.70 * dpi);
    float cursorCov = nearHead
        ? (1.0 - smoothstep(-aaCursor * 0.45, aaCursor * 0.85, dFused))
        : 0.0;

    // A short shutter can exhaust its samples before the cursor blooms back.
    // Keep the head through that interval. max() below avoids double opacity.
    float cursorBodyA = cursorCov * lerp(trailPeakOpacity, arrowFillColor.a, cursorPresence);
    float trailBodyA = trailCoreAlpha * trailPeakOpacity;

    float bodyA = saturate(max(trailBodyA, cursorBodyA));

    float3 dynamicTrailCore = trailCoreColor.rgb;
    float3 dynamicTrailEdge = trailEdgeColor.rgb;
    if (trailStyle == 4)
    {
        float3 irid = 0.56 + 0.44 * cos(fluidPhase + float3(0.0, 2.094, 4.188));
        dynamicTrailCore = lerp(trailCoreColor.rgb, irid, 0.78);
        dynamicTrailEdge = lerp(trailEdgeColor.rgb, saturate(irid * 1.15), 0.85);
    }

    // Expand the white center across the local ribbon as speed rises. Preserve
    // the theme on the shoulders instead of washing out the full silhouette.
    float profile = 1.0 - smoothstep(0.15 * heat, 0.32 + 0.68 * heat, crossTrail);
    float3 shoulders = lerp(dynamicTrailCore, dynamicTrailEdge, 0.32 * heat);
    float3 whiteHot = lerp(trailCoreColor.rgb, float3(1, 1, 1), 0.96);
    dynamicTrailCore = lerp(shoulders, whiteHot, heat * profile);
    dynamicTrailEdge = lerp(dynamicTrailEdge, arrowShadowColor.rgb, heat * 0.52);

    float gradT = saturate((rel.y + cursorSize * 0.35) / max(cursorSize * 1.1, 1.0));
    float3 restGradRGB = saturate(lerp(arrowFillColor.rgb * 1.04, arrowFillColor.rgb * 0.91, gradT));
    float colorMix = saturate(cursorCov * cursorPresence);
    float3 bodyRGB = lerp(dynamicTrailCore, restGradRGB, colorMix);

    float3 outRGB = float3(0.0, 0.0, 0.0);
    float outA = 0.0;

    // Layer A: Subtle trail outer contrast edge / luminous neon or fluid halo
    float haloBoost = (trailStyle == 1 || trailStyle == 4) ? (0.60 + glowBoost * 0.95) : (0.38 + glowBoost * 0.85);
    float trailHaloA = saturate(trailGlowAlpha * (trailEdgeColor.a * haloBoost + 0.32 * heat));
    if (trailHaloA > 0.0005)
    {
        outRGB = dynamicTrailEdge * trailHaloA;
        outA = trailHaloA;
    }

    // Layer B: Soft offset drop shadow + Skydive micro-aura under resting cursor shape
    [branch]
    if (nearHead && cursorPresence > 0.005)
    {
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

    [branch]
    if (slashParams.z > 0.0)
    {
        float4 light = SlashLight(rel, blade, rHead, dpi);
        outRGB = light.rgb + outRGB * (1.0 - light.a);
        outA = light.a + outA * (1.0 - light.a);
    }

    // Layer D: Refined contrast rim around resting cursor shape
    // Boost rim width on slender shapes (IBeam / Cross) and high-contrast themes (Obsidian / Invert)
    // so dark stems stay razor-sharp against dark editor backgrounds.
    if (nearHead && rimPresence > 0.005)
    {
        float prevSlender = (prevShape == 2 || prevShape == 7) ? 1.0 : 0.0;
        float currSlender = (currShape == 2 || currShape == 7) ? 1.0 : 0.0;
        float slenderFactor = lerp(prevSlender, currSlender, shapeBlend);
        float highContrastBoost = smoothstep(0.92, 0.98, arrowRimColor.a);
        float rimWidth = (lerp(1.05, 1.52, slenderFactor) + 0.22 * highContrastBoost) * dpi;
        float outerExtend = (0.35 * slenderFactor + 0.20 * highContrastBoost) * dpi;
        float rimMask = smoothstep(-rimWidth - aaCursor, -rimWidth * 0.32, dCursor) *
                        (1.0 - smoothstep(-aaCursor * 0.30, aaCursor * 0.72 + outerExtend, dCursor));
        float rimA = rimMask * arrowRimColor.a * rimPresence;
        if (rimA > 0.0005)
        {
            float3 rPremul = arrowRimColor.rgb * rimA;
            outRGB = rPremul + outRGB * (1.0 - rimA);
            outA = rimA + outA * (1.0 - rimA);
        }
    }

    // Layer E: Subtle tactile click ripple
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

    outRGB *= masterOpacity;
    outA = saturate(outA * masterOpacity);
    outRGB = min(max(outRGB, 0.0), outA);
    return float4(outRGB, outA);
}
)HLSL";

inline std::string GetFluidCursorHLSL() {
    std::string src(kFluidCursorHLSL_Part1);
    src += kGrabHLSL;
    src += kFluidCursorHLSL_Part2;
    src += kSlashHLSL;
    src += kFluidCursorHLSL_Part3;
    return src;
}

} // namespace fc
