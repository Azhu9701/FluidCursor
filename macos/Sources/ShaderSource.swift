import Foundation

let kShaderSource = """
#include <metal_stdlib>
using namespace metal;

struct VOut {
    float4 pos [[position]];
};

vertex VOut vs_main(uint vid [[vertex_id]]) {
    float2 p;
    p.x = (vid == 1) ? 3.0f : -1.0f;
    p.y = (vid == 2) ? 3.0f : -1.0f;
    VOut o;
    o.pos = float4(p, 0.0f, 1.0f);
    return o;
}

inline float sat(float x) { return clamp(x, 0.0f, 1.0f); }
inline float3 sat(float3 x) { return clamp(x, 0.0f, 1.0f); }

inline float smin(float a, float b, float k) {
    if (k <= 1e-4f) return min(a, b);
    float h = max(k - abs(a - b), 0.0f) / k;
    return min(a, b) - h * h * k * 0.25f;
}

inline float smax(float a, float b, float k) {
    return -smin(-a, -b, k);
}

inline float sdSegment(float2 p, float2 a, float2 b) {
    float2 pa = p - a;
    float2 ba = b - a;
    float h = sat(dot(pa, ba) / max(dot(ba, ba), 1e-6f));
    return length(pa - ba * h);
}

inline float sdTriangle(float2 p, float2 p0, float2 p1, float2 p2) {
    float2 e0 = p1 - p0;
    float2 e1 = p2 - p1;
    float2 e2 = p0 - p2;

    float2 v0 = p - p0;
    float2 v1 = p - p1;
    float2 v2 = p - p2;

    float2 pq0 = v0 - e0 * sat(dot(v0, e0) / max(dot(e0, e0), 1e-6f));
    float2 pq1 = v1 - e1 * sat(dot(v1, e1) / max(dot(e1, e1), 1e-6f));
    float2 pq2 = v2 - e2 * sat(dot(v2, e2) / max(dot(e2, e2), 1e-6f));

    float crossArea = e0.x * e2.y - e0.y * e2.x;
    float s = (crossArea >= 0.0f) ? 1.0f : -1.0f;
    float2 d = min(
        min(float2(dot(pq0, pq0), s * (v0.x * e0.y - v0.y * e0.x)),
            float2(dot(pq1, pq1), s * (v1.x * e1.y - v1.y * e1.x))),
        float2(dot(pq2, pq2), s * (v2.x * e2.y - v2.y * e2.x)));

    float inside = (d.y > 0.0f) ? -1.0f : 1.0f;
    return sqrt(max(d.x, 0.0f)) * inside;
}

// OpenAI Skydive inspired rounded stemless dart with built-in velocity morphing
inline float sdArrowShape(float2 rel, float L, float rHead, float angle, float morph) {
    float ca = cos(angle);
    float sa = sin(angle);
    float2 fwd = float2(ca, sa);
    float2 side = float2(-sa, ca);
    float2 pLocal = float2(dot(rel, fwd), dot(rel, side));

    float mWing = smoothstep(0.0f, 0.62f, morph);
    float mLen = smoothstep(0.14f, 0.88f, morph);
    float mCorner = smoothstep(0.24f, 0.88f, morph);

    float baseTipR = L * 0.100f;
    float baseW = L * 0.435f;

    float midPulse = sin(sat(morph) * M_PI_F);
    float targetHeadR = rHead * (1.0f - 0.14f * midPulse);
    float rCorner = mix(baseTipR, targetHeadR, mCorner);

    float ax = mix(-baseTipR, 0.0f, mCorner);
    float backX = mix(-(L - baseTipR), 0.0f, mLen);
    float halfW = mix(max(baseW - baseTipR, 0.5f), 0.0f, pow(mWing, 0.75f));

    float2 A = float2(ax, 0.0f);
    float dSeg = sdSegment(pLocal, A, float2(backX, 0.0f)) - rCorner;

    float dTri;
    if (halfW <= 0.15f || abs(ax - backX) <= 0.15f) {
        dTri = dSeg;
    } else {
        float2 B = float2(backX, halfW);
        float2 C = float2(backX, -halfW);
        float triRaw = sdTriangle(pLocal, A, B, C) - rCorner;
        float wBlend = smoothstep(0.15f, 1.0f, halfW);
        dTri = mix(dSeg, triRaw, wBlend);
    }

    float notchFade = 1.0f - smoothstep(0.0f, 0.36f, morph);
    if (notchFade > 0.001f) {
        float notchPush = (1.0f - notchFade) * L * 0.75f;
        float2 notchCenter = float2(-(L * 1.18f + notchPush), 0.0f);
        float notchR = L * 0.39f;
        float dNotch = length(pLocal - notchCenter) - notchR;
        float kNotch = L * 0.09f;
        dTri = smax(dTri, -dNotch, kNotch);
    }

    return dTri;
}

// Uniform float layout (see FluidRenderer.fillUniforms)
// 0,1 window origin (global pts)  2,3 drawable px  4,5 head global pts
// 6 morph  7 angle  8 arrowSizePt  9 trailHeadRadiusPt  10 scale  11 showCursor
// 12 clickScale  13 trailPeakOpacity  14 glowBoost  15 trailCount
// 16-35 colors  36-39 trailCoreEnd  40-43 trailEdgeEnd  44 glowMode  45 edgeSharpness
// 46 speedNorm  47 speedTint  48-51 trailHot  52 slashStrength  53 stopFlash
// 54..245 trail nodes (x,y,radius,alpha)  246 particleCount  247+ particles (x,y,radius,alpha)
fragment float4 fs_main(float4 pos [[position]], constant float *u [[buffer(0)]]) {
    float2 origin = float2(u[0], u[1]);
    float2 head = float2(u[4], u[5]);
    float morph = sat(u[6]);
    float angle = u[7];
    float scale = u[10];
    float showCursor = u[11];
    float trailPeakOpacity = u[13];
    float glowBoost = u[14];
    int trailCount = int(u[15]);
    float4 arrowFill = float4(u[16], u[17], u[18], u[19]);
    float4 arrowRim = float4(u[20], u[21], u[22], u[23]);
    float4 arrowShadow = float4(u[24], u[25], u[26], u[27]);
    float4 trailCore = float4(u[28], u[29], u[30], u[31]);
    float4 trailEdge = float4(u[32], u[33], u[34], u[35]);
    float4 trailCoreEnd = float4(u[36], u[37], u[38], u[39]);
    float4 trailEdgeEnd = float4(u[40], u[41], u[42], u[43]);
    float glowMode = u[44];
    float speedNorm = clamp(u[46], 0.0f, 1.5f);
    float speedTint = max(u[47], 0.0f);
    float4 trailHot = float4(u[48], u[49], u[50], u[51]);
    float slashStrength = sat(u[52]);
    float stopFlash = u[53];
    // 速度热度：0 = 慢速本色，1 = 全速白热
    float heat = sat(speedNorm) * sat(speedTint);

    float dpi = scale;
    // 边缘锐度因子：1.0 = 默认；<1 更锐（AA 与阴影收窄）
    float sharp = max(u[45], 0.05f) / 0.5f;
    sharp = clamp(sharp, 0.5f, 2.0f);
    float2 headPx = (head - origin) * scale;
    float2 rel = pos.xy - headPx;
    float cursorSize = u[8] * u[12] * scale;
    float rHead = u[9] * scale;

    float ca = cos(angle);
    float sa = sin(angle);
    float2 fwd = float2(ca, sa);

    float dCursor = 1e6f;
    if (showCursor > 0.5f) {
        dCursor = sdArrowShape(rel, cursorSize, rHead, angle, morph);
    }

    float trailCoreAlpha = 0.0f;
    float trailGlowAlpha = 0.0f;
    float dTrailNear = 1e6f;
    float trailNearAlpha = 0.0f;
    // 沿长度渐变：头节点 alpha 作为参考，像素取「覆盖最强的那一段」的颜色
    float refA = 1.0f;
    if (trailCount >= 1) refA = max(u[54 + 3], 1e-4f);
    float3 winCore = trailCore.rgb;
    float3 winEdge = trailEdge.rgb;
    // 空间斩击刀光：细锐核心（只在高速出现，由 slashStrength 控制）
    float bladeAlpha = 0.0f;
    float3 bladeColor = trailHot.rgb;

    float aaTrail = max(0.55f, 0.55f * dpi) * sharp;
    // 强发光主题：外晕加宽，形成明显的辉光
    float glowRadius = max(3.2f * dpi, rHead * 1.3f) * (1.0f + glowMode * 0.9f) * (1.0f + heat * 0.22f);

    float headInset = (showCursor > 0.5f)
        ? (1.0f - smoothstep(0.10f, 0.65f, morph)) * (cursorSize * 0.38f)
        : 0.0f;
    float headRadScale = (showCursor > 0.5f)
        ? mix(0.55f, 1.0f, smoothstep(0.08f, 0.58f, morph))
        : 1.0f;

    if (trailCount >= 2) {
        int segCount = min(trailCount - 1, 47);
        for (int i = 0; i < segCount; ++i) {
            int ia = 54 + 4 * i;
            int ib = ia + 4;
            float2 nA = float2(u[ia], u[ia + 1]) - origin;
            float2 nB = float2(u[ib], u[ib + 1]) - origin;
            nA *= scale;
            nB *= scale;
            float nAr = u[ia + 2] * scale;
            float nBr = u[ib + 2] * scale;
            float nAa = u[ia + 3];
            float nBa = u[ib + 3];

            if (i == 0 && headInset > 0.01f) {
                nA -= fwd * headInset;
                nAr *= headRadScale;
            }
            if (i == 0 && segCount > 1 && headInset > 0.01f) {
                nB -= fwd * (headInset * 0.35f);
            }

            float maxR = max(nAr, nBr) + glowRadius + aaTrail;
            float2 segMin = min(nA, nB) - maxR;
            float2 segMax = max(nA, nB) + maxR;
            if (pos.x < segMin.x || pos.x > segMax.x || pos.y < segMin.y || pos.y > segMax.y) continue;

            float2 ba = nB - nA;
            float2 pa = pos.xy - nA;
            float h = sat(dot(pa, ba) / max(dot(ba, ba), 1e-5f));
            float rSeg = mix(nAr, nBr, h);
            float aSeg = mix(nAa, nBa, h);
            float dSeg = length(pa - ba * h) - rSeg;

            if (slashStrength > 0.002f) {
                float rBlade = max(0.7f * dpi, rSeg * 0.28f);
                float dBlade = length(pa - ba * h) - rBlade;
                float bladeCov = 1.0f - smoothstep(-0.45f * dpi, 0.85f * dpi, dBlade);
                // 越靠近头越亮，形成刀锋由亮到暗的收尾
                float bA = bladeCov * aSeg * (0.55f + 0.45f * aSeg);
                if (bA > bladeAlpha) {
                    bladeAlpha = bA;
                    float tb = sat(aSeg / refA);
                    bladeColor = mix(trailCoreEnd.rgb, trailCore.rgb, tb);
                    bladeColor = mix(bladeColor, trailHot.rgb, sat(heat * 0.6f));
                }
            }

            float cov = 1.0f - smoothstep(-aaTrail * 0.55f, aaTrail * 0.95f, dSeg);
            float covA = cov * aSeg;
            float tt = sat(aSeg / refA);
            if (covA > trailCoreAlpha) {
                trailCoreAlpha = covA;
                winCore = mix(trailCoreEnd.rgb, trailCore.rgb, tt);
                winCore = mix(winCore, trailHot.rgb, sat(heat * 0.5f));
            }

            float gCov = exp(-max(dSeg, 0.0f) / max(glowRadius * 0.48f, 1.0f))
                         * (1.0f - smoothstep(0.0f, glowRadius, dSeg));
            float gA = gCov * aSeg;
            if (gA > trailGlowAlpha) {
                trailGlowAlpha = gA;
                winEdge = mix(trailEdgeEnd.rgb, trailEdge.rgb, tt);
                winEdge = mix(winEdge, trailHot.rgb, sat(heat * 0.45f));
            }

            if (i < 5) {
                if (dSeg < dTrailNear) {
                    dTrailNear = dSeg;
                    trailNearAlpha = aSeg;
                }
            }
        }
    }

    float cursorPresence = (showCursor > 0.5f) ? (1.0f - smoothstep(0.08f, 0.85f, morph)) : 0.0f;
    float rimPresence = (showCursor > 0.5f) ? (1.0f - smoothstep(0.04f, 0.62f, morph)) : 0.0f;

    float meltStrength = sin(sat(morph) * M_PI_F) * step(0.02f, trailNearAlpha);
    float dFused = (showCursor > 0.5f && meltStrength > 0.01f && dTrailNear < 1e5f)
        ? smin(dCursor, dTrailNear, meltStrength * rHead * 0.38f)
        : dCursor;

    float aaCursor = max(0.5f, 0.52f * dpi) * sharp;
    float cursorCov = (showCursor > 0.5f)
        ? (1.0f - smoothstep(-aaCursor * 0.45f, aaCursor * 0.85f, dFused))
        : 0.0f;

    float cursorMeltMask = (showCursor > 0.5f) ? (1.0f - smoothstep(0.72f, 0.96f, morph)) : 0.0f;
    float cursorBodyA = cursorCov * mix(trailPeakOpacity, arrowFill.a, cursorPresence) * cursorMeltMask;
    // 越快越实：只是略增实体感，避免高速时糊成一条粗带
    float trailBodyA = trailCoreAlpha * trailPeakOpacity * (1.0f + heat * 0.12f);
    float bodyA = sat(max(trailBodyA, cursorBodyA));

    float gradT = sat((rel.y + cursorSize * 0.35f) / max(cursorSize * 1.1f, 1.0f));
    float3 restGradRGB = sat(mix(arrowFill.rgb * 1.04f, arrowFill.rgb * 0.91f, gradT));
    float colorMix = sat(cursorCov * cursorPresence);
    float3 bodyRGB = mix(winCore, restGradRGB, colorMix);

    float3 outRGB = float3(0.0f);
    float outA = 0.0f;

    // Layer A: trail outer halo
    float trailHaloA = sat(trailGlowAlpha * trailEdge.a * (0.38f + glowBoost * 0.85f) * (1.0f + glowMode * 0.7f) * (1.0f + heat * 0.45f));
    if (trailHaloA > 0.0005f) {
        outRGB = winEdge * trailHaloA;
        outA = trailHaloA;
    }

    // Layer B: drop shadow + aura under resting cursor
    if (cursorPresence > 0.005f) {
        float2 shadowOff = float2(0.0f, 1.35f * dpi);
        float dShadow = sdArrowShape(rel - shadowOff, cursorSize, rHead, angle, morph);
        float shadowBlur = 2.3f * dpi;
        float shadowCov = exp(-max(dShadow + 0.3f * dpi, 0.0f) / max(shadowBlur * 0.42f, 1.0f))
                          * (1.0f - smoothstep(-0.4f * dpi, shadowBlur * 1.35f, dShadow));
        float sA = shadowCov * arrowShadow.a * cursorPresence;
        if (sA > 0.0005f) {
            float3 sPremul = arrowShadow.rgb * sA;
            outRGB = sPremul + outRGB * (1.0f - sA);
            outA = sA + outA * (1.0f - sA);
        }

        float auraFade = cursorPresence * (0.22f + glowBoost * 0.85f);
        if (auraFade > 0.01f && dFused < 8.0f * dpi) {
            float auraR = 4.2f * dpi;
            float auraCov = exp(-max(dFused, 0.0f) / max(auraR * 0.45f, 1.0f))
                            * (1.0f - smoothstep(0.0f, auraR, dFused));
            float aA = auraCov * trailEdge.a * auraFade * 0.42f;
            if (aA > 0.0005f) {
                float3 aPremul = winEdge * aA;
                outRGB = aPremul + outRGB * (1.0f - aA);
                outA = aA + outA * (1.0f - aA);
            }
        }
    }

    // Layer C: unified body
    if (bodyA > 0.0005f) {
        float3 bPremul = bodyRGB * bodyA;
        outRGB = bPremul + outRGB * (1.0f - bodyA);
        outA = bodyA + outA * (1.0f - bodyA);
    }

    // 空间斩击：细锐加法刀光核心 + 头部冲击闪光
    if (slashStrength > 0.002f) {
        float slashA = sat(bladeAlpha * slashStrength * 1.25f);
        if (slashA > 0.002f) {
            outRGB += bladeColor * slashA;
            outA = sat(outA + slashA);
        }
        // 沿运动方向拉长的火花头：像刀锋擦过的瞬间
        float2 fwdV = float2(cos(angle), sin(angle));
        float al = dot(rel, fwdV);
        float pe = dot(rel, float2(-fwdV.y, fwdV.x));
        float flashR = max(rHead * 1.15f, 1.0f);
        float fe = exp(-(al * al) / (2.0f * flashR * flashR * 1.8f)
                       - (pe * pe) / (2.0f * flashR * flashR * 0.22f));
        float flash = fe * slashStrength * 1.05f;
        if (flash > 0.002f) {
            outRGB += trailHot.rgb * flash * 0.72f;
            outA = sat(outA + flash * 0.75f);
        }
    }

    // Layer D: contrast rim
    if (rimPresence > 0.005f) {
        float rimWidth = 0.8f * dpi * sharp;
        float rimMask = smoothstep(-rimWidth - aaCursor, -rimWidth * 0.32f, dCursor)
                        * (1.0f - smoothstep(-aaCursor * 0.30f, aaCursor * 0.72f, dCursor));
        float rimA = rimMask * arrowRim.a * rimPresence;
        if (rimA > 0.0005f) {
            float3 rPremul = arrowRim.rgb * rimA;
            outRGB = rPremul + outRGB * (1.0f - rimA);
            outA = rimA + outA * (1.0f - rimA);
        }
    }

    // 火花粒子：加法混入，边缘柔和
    int particleCount = int(u[247 - 1]);
    if (particleCount > 0) {
        float sparkA = 0.0f;
        int pLoop = min(particleCount, 48);
        for (int i = 0; i < pLoop; ++i) {
            int b = 247 + 4 * i;
            float2 pp = (float2(u[b], u[b + 1]) - origin) * scale;
            float pr = max(u[b + 2] * scale, 0.6f * dpi);
            float pa = u[b + 3];
            float d = length(pos.xy - pp);
            float cov = 1.0f - smoothstep(pr * 0.45f, pr * 1.35f, d);
            sparkA = max(sparkA, cov * pa);
        }
        if (sparkA > 0.002f) {
            outRGB += mix(trailCore.rgb, trailHot.rgb, 0.6f) * sparkA * 1.05f;
            outA = sat(outA + sparkA * 0.95f);
        }
    }

    // 急停闪光：速度骤降时以光标为中心炸一下，0.26s 内淡出
    if (stopFlash > 0.001f && stopFlash < 0.999f) {
        float ease = 1.0f - pow(1.0f - stopFlash, 3.0f);
        float fade = (1.0f - stopFlash) * (1.0f - stopFlash);
        float rNow = length(rel);
        // 扩散环
        float ringR = mix(rHead * 0.9f, rHead * 6.5f, ease);
        float ringW = max(1.1f * dpi, 0.9f);
        float ringD = abs(rNow - ringR) - ringW;
        float ring = 1.0f - smoothstep(-0.7f * dpi, 1.3f * dpi, ringD);
        // 中心爆闪
        float bloom = exp(-rNow / max(rHead * 1.3f, 1.0f));
        float fA = sat((ring * 0.5f + bloom * 0.85f) * fade);
        if (fA > 0.002f) {
            outRGB += trailHot.rgb * fA;
            outA = sat(outA + fA);
        }
    }

    outA = sat(outA);
    outRGB = clamp(outRGB, float3(0.0f), float3(outA));
    return float4(outRGB, outA);
}
"""
