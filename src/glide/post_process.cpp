#include "glide/post_process.hpp"

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

namespace nfs::glide {

namespace {

constexpr GLenum GL_RGBA16F_ENUM = 0x881A;
constexpr GLenum GL_HALF_FLOAT_ENUM = 0x140B;

std::string vertexPreamble(platform::GlApiKind kind, bool modernGl)
{
    if (modernGl)
    {
        if (kind == platform::GlApiKind::Es)
        {
            return "#version 300 es\nprecision highp float;\n#define NFS_MODERN_GL 1\n#define ATTR in\n#define VARY_OUT out\n";
        }
        return "#version 330 compatibility\n#define NFS_MODERN_GL 1\n#define ATTR in\n#define VARY_OUT out\n";
    }
    if (kind == platform::GlApiKind::Es)
    {
        return "precision mediump float;\n#define NFS_MODERN_GL 0\n#define ATTR attribute\n#define VARY_OUT varying\n";
    }
    return "#version 110\n#define NFS_MODERN_GL 0\n#define ATTR attribute\n#define VARY_OUT varying\n";
}

std::string fragmentPreamble(platform::GlApiKind kind, bool modernGl)
{
    if (modernGl)
    {
        if (kind == platform::GlApiKind::Es)
        {
            return "#version 300 es\nprecision highp float;\n#define NFS_MODERN_GL 1\n#define VARY_IN in\n#define TEX2D texture\nout vec4 nfsFragColor;\n#define FRAG_OUT nfsFragColor\n";
        }
        return "#version 330 compatibility\n#define NFS_MODERN_GL 1\n#define VARY_IN in\n#define TEX2D texture\nout vec4 nfsFragColor;\n#define FRAG_OUT nfsFragColor\n";
    }
    if (kind == platform::GlApiKind::Es)
    {
        return "precision mediump float;\n#define NFS_MODERN_GL 0\n#define VARY_IN varying\n#define TEX2D texture2D\n#define FRAG_OUT gl_FragColor\n";
    }
    return "#version 110\n#define NFS_MODERN_GL 0\n#define VARY_IN varying\n#define TEX2D texture2D\n#define FRAG_OUT gl_FragColor\n";
}

constexpr float QUAD_POSITIONS[4][2] = {
    {-1.0F, +1.0F},
    {-1.0F, -1.0F},
    {+1.0F, +1.0F},
    {+1.0F, -1.0F},
};

constexpr float QUAD_UVS[4][2] = {
    {0.0F, 1.0F},
    {0.0F, 0.0F},
    {1.0F, 1.0F},
    {1.0F, 0.0F},
};

const char* QUAD_VERTEX_BODY = R"(
ATTR vec2 aPosition;
ATTR vec2 aTexCoord;

VARY_OUT vec2 vTexCoord;

void main()
{
    vTexCoord = aTexCoord;
    gl_Position = vec4(aPosition, 0.0, 1.0);
}
)";

/* Strict linear-space HDR bright-pass with 4-tap box downsample & firefly clamp.
 * Only genuine HDR peaks (headlights, brake lights, specular sun glints) bloom —
 * never normal grey asphalt, menus, or HUD text. */
const char* BRIGHT_FRAGMENT_BODY = R"(
VARY_IN vec2 vTexCoord;

uniform sampler2D uSource;
uniform vec2 uTexelSize;
uniform float uGamma;

vec3 toLinearHdr(vec3 c)
{
    vec3 clamped = max(c, vec3(0.0));
    vec3 low = pow(min(clamped, vec3(1.0)), vec3(2.2));
    vec3 high = vec3(1.0) + max(clamped - vec3(1.0), vec3(0.0)) * 2.2;
    return mix(low, high, step(vec3(1.0), clamped));
}

void main()
{
    vec2 halfT = uTexelSize * 0.5;
    vec3 c0 = TEX2D(uSource, vTexCoord + vec2(-halfT.x, -halfT.y)).rgb;
    vec3 c1 = TEX2D(uSource, vTexCoord + vec2( halfT.x, -halfT.y)).rgb;
    vec3 c2 = TEX2D(uSource, vTexCoord + vec2(-halfT.x,  halfT.y)).rgb;
    vec3 c3 = TEX2D(uSource, vTexCoord + vec2( halfT.x,  halfT.y)).rgb;

    vec3 lin = (toLinearHdr(c0) + toLinearHdr(c1) + toLinearHdr(c2) + toLinearHdr(c3)) * 0.25;
    float luma = dot(lin, vec3(0.2126, 0.7152, 0.0722));
    float threshold = 0.92;
    float knee = 0.18;
    float soft = clamp(luma - threshold + knee, 0.0, 2.0 * knee);
    soft = (soft * soft) / (4.0 * knee + 0.0001);
    float contrib = max(soft, luma - threshold) / max(luma, 0.0001);
    vec3 bloom = min(lin * max(contrib, 0.0), vec3(3.5));
    FRAG_OUT = vec4(bloom, 1.0);
}
)";

const char* BLUR_FRAGMENT_BODY = R"(
VARY_IN vec2 vTexCoord;

uniform sampler2D uSource;
uniform vec2 uDirection;

void main()
{
    vec3 sum = TEX2D(uSource, vTexCoord).rgb * 0.227027;
    sum += TEX2D(uSource, vTexCoord + uDirection * 1.384615).rgb * 0.316216;
    sum += TEX2D(uSource, vTexCoord - uDirection * 1.384615).rgb * 0.316216;
    sum += TEX2D(uSource, vTexCoord + uDirection * 3.230769).rgb * 0.070270;
    sum += TEX2D(uSource, vTexCoord - uDirection * 3.230769).rgb * 0.070270;
    FRAG_OUT = vec4(sum, 1.0);
}
)";

/* Half-res Depth-Buffer SSAO using Glide's exact 1/w depth mapping (depth = 1 - 1/W).
 * Adds crisp contact shadows under cars, wheel arches, guardrails, curbs, and walls. */
const char* SSAO_FRAGMENT_BODY = R"(
VARY_IN vec2 vTexCoord;

uniform sampler2D uDepth;
uniform vec2 uTexelSize;
uniform float uAspect;

float glideViewZ(float d)
{
    return 1.0 / max(1.0 - d, 0.00004);
}

vec3 viewPosFromDepth(vec2 uv, float d)
{
    float z = glideViewZ(d);
    vec2 ndc = uv * 2.0 - 1.0;
    float aspect = max(uAspect, 1.0);
    return vec3(ndc.x * z * (0.585 * aspect), ndc.y * z * 0.585, -z);
}

float hash12(vec2 p)
{
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

void main()
{
    float centerD = TEX2D(uDepth, vTexCoord).r;
    /* Ignore cleared sky background (W > 10000) and near 2D HUD overlays (W < 1.02). */
    if (centerD >= 0.9999 || centerD <= 0.02)
    {
        FRAG_OUT = vec4(1.0, 1.0, 1.0, 1.0);
        return;
    }

    vec3 centerPos = viewPosFromDepth(vTexCoord, centerD);
    float centerZ = -centerPos.z;

    float dL = TEX2D(uDepth, vTexCoord - vec2(uTexelSize.x, 0.0)).r;
    float dR = TEX2D(uDepth, vTexCoord + vec2(uTexelSize.x, 0.0)).r;
    float dB = TEX2D(uDepth, vTexCoord - vec2(0.0, uTexelSize.y)).r;
    float dT = TEX2D(uDepth, vTexCoord + vec2(0.0, uTexelSize.y)).r;

    vec3 posX = abs(dR - centerD) < abs(centerD - dL)
                    ? viewPosFromDepth(vTexCoord + vec2(uTexelSize.x, 0.0), dR) - centerPos
                    : centerPos - viewPosFromDepth(vTexCoord - vec2(uTexelSize.x, 0.0), dL);
    vec3 posY = abs(dT - centerD) < abs(centerD - dB)
                    ? viewPosFromDepth(vTexCoord + vec2(0.0, uTexelSize.y), dT) - centerPos
                    : centerPos - viewPosFromDepth(vTexCoord - vec2(0.0, uTexelSize.y), dB);

    vec3 rawN = cross(posX, posY);
    vec3 normal = length(rawN) > 0.00001 ? normalize(rawN) : vec3(0.0, 0.0, 1.0);
    if (normal.z < 0.0)
    {
        normal = -normal;
    }

    float aspect = max(uAspect, 1.0);
    float angleOffset = hash12(gl_FragCoord.xy) * 6.2831853;
    float screenRadius = clamp(1.25 / max(centerZ, 4.0), 0.008, 0.032);
    float maxRange = clamp(centerZ * 0.24, 0.5, 450.0);

    float occ = 0.0;
    for (int i = 0; i < 8; ++i)
    {
        float fi = float(i);
        float angle = angleOffset + fi * 2.3999632; /* Golden angle */
        float r = screenRadius * (0.28 + 0.72 * ((fi + 0.5) / 8.0));
        vec2 offset = vec2(cos(angle) / aspect, sin(angle)) * r;
        vec2 sampleUv = clamp(vTexCoord + offset, vec2(0.001), vec2(0.999));
        float sampleD = TEX2D(uDepth, sampleUv).r;
        if (sampleD >= 0.9999 || sampleD <= 0.02)
        {
            continue;
        }
        vec3 diff = viewPosFromDepth(sampleUv, sampleD) - centerPos;
        float dist = length(diff);
        if (dist > 0.001 && dist < maxRange)
        {
            float ndot = max(dot(normal, diff / dist) - 0.12, 0.0);
            float atten = 1.0 - (dist / maxRange);
            occ += ndot * atten * atten;
        }
    }

    float ao = clamp(1.0 - (occ / 8.0) * 2.45, 0.16, 1.0);
    FRAG_OUT = vec4(ao, ao, ao, 1.0);
}
)";

/* Depth-aware separable bilateral blur for smooth, halo-free SSAO. */
const char* SSAO_BLUR_FRAGMENT_BODY = R"(
VARY_IN vec2 vTexCoord;

uniform sampler2D uAo;
uniform sampler2D uDepth;
uniform vec2 uDirection;

void main()
{
    float centerD = TEX2D(uDepth, vTexCoord).r;
    float centerW = 1.0 / max(1.0 - centerD, 0.00004);
    float centerAo = TEX2D(uAo, vTexCoord).r;
    float sum = centerAo * 0.30;
    float wSum = 0.30;

    for (int i = -2; i <= 2; ++i)
    {
        if (i == 0)
        {
            continue;
        }
        vec2 uv = clamp(vTexCoord + uDirection * float(i), vec2(0.001), vec2(0.999));
        float d = TEX2D(uDepth, uv).r;
        float sampleW = 1.0 / max(1.0 - d, 0.00004);
        float ao = TEX2D(uAo, uv).r;
        float relDiff = abs(sampleW - centerW) / max(centerW, 1.0);
        float depthWeight = exp(-relDiff * 14.0);
        float spatial = (i == -1 || i == 1) ? 0.24 : 0.11;
        float w = spatial * depthWeight;
        sum += ao * w;
        wSum += w;
    }

    float outAo = sum / max(wSum, 0.0001);
    FRAG_OUT = vec4(outAo, outAo, outAo, 1.0);
}
)";

/* Final Next-Gen Filmic Composite:
 *   - FXAA subpixel edge AA (in sRGB)
 *   - Linear-space conversion preserving HDR peaks > 1.0
 *   - Depth-buffer SSAO contact shadows (3D race world only)
 *   - Depth-aware Screen-Space Road Reflections (SSR) on asphalt/wet roads
 *   - 3-level progressive linear HDR bloom
 *   - Speed-reactive radial motion blur (screen edges only during race)
 *   - Calibrated Linear ACES Filmic Tone Mapping (0.62 pre-scale -> deep blacks, zero washout!)
 *   - Linear -> sRGB encode + subtle CAS sharpening + race-only vignette */
const char* COMPOSITE_FRAGMENT_BODY = R"(
VARY_IN vec2 vTexCoord;

uniform sampler2D uSource;
uniform sampler2D uDepth;
uniform sampler2D uAo;
uniform sampler2D uBloom0;
uniform sampler2D uBloom1;
uniform sampler2D uBloom2;
uniform vec2 uTexelSize;
uniform vec4 uFlags0;  /* x=fxaa, y=inRace, z=hasDepth, w=hasAo */
uniform vec4 uFlags1;  /* x=bloomIntensity, y=ssaoIntensity, z=ssrIntensity, w=rainFactor */
uniform vec4 uParams;  /* x=sharpenStrength, y=motionBlurStrength, z=exposure, w=toneMode */
uniform float uGamma;

float rgbLuma(vec3 rgb)
{
    return dot(rgb, vec3(0.299, 0.587, 0.114));
}

vec3 srgbToLinearHdr(vec3 c)
{
    vec3 clamped = max(c, vec3(0.0));
    vec3 low = pow(min(clamped, vec3(1.0)), vec3(2.2));
    vec3 high = vec3(1.0) + max(clamped - vec3(1.0), vec3(0.0)) * 2.2;
    return mix(low, high, step(vec3(1.0), clamped));
}

vec3 linearToSrgb(vec3 c)
{
    return pow(max(c, vec3(0.0)), vec3(1.0 / 2.2));
}

vec3 sampleFxaa(vec2 uv)
{
    vec3 rgbNW = TEX2D(uSource, uv + vec2(-1.0, -1.0) * uTexelSize).rgb;
    vec3 rgbNE = TEX2D(uSource, uv + vec2( 1.0, -1.0) * uTexelSize).rgb;
    vec3 rgbSW = TEX2D(uSource, uv + vec2(-1.0,  1.0) * uTexelSize).rgb;
    vec3 rgbSE = TEX2D(uSource, uv + vec2( 1.0,  1.0) * uTexelSize).rgb;
    vec3 rgbM  = TEX2D(uSource, uv).rgb;

    float lumaNW = rgbLuma(min(rgbNW, vec3(1.0)));
    float lumaNE = rgbLuma(min(rgbNE, vec3(1.0)));
    float lumaSW = rgbLuma(min(rgbSW, vec3(1.0)));
    float lumaSE = rgbLuma(min(rgbSE, vec3(1.0)));
    float lumaM  = rgbLuma(min(rgbM,  vec3(1.0)));

    float lumaMin = min(lumaM, min(min(lumaNW, lumaNE), min(lumaSW, lumaSE)));
    float lumaMax = max(lumaM, max(max(lumaNW, lumaNE), max(lumaSW, lumaSE)));
    float lumaRange = lumaMax - lumaMin;

    if (lumaRange < max(0.04, lumaMax * 0.14))
    {
        return rgbM;
    }

    vec2 dir;
    dir.x = -((lumaNW + lumaNE) - (lumaSW + lumaSE));
    dir.y =  ((lumaNW + lumaSW) - (lumaNE + lumaSE));

    float dirReduce = max((lumaNW + lumaNE + lumaSW + lumaSE) * 0.03125, 0.0078125);
    float rcpDirMin = 1.0 / (min(abs(dir.x), abs(dir.y)) + dirReduce);
    dir = clamp(dir * rcpDirMin, vec2(-6.0, -6.0), vec2(6.0, 6.0)) * uTexelSize;

    vec3 rgbA = 0.5 * (
        TEX2D(uSource, uv + dir * (1.0 / 3.0 - 0.5)).rgb +
        TEX2D(uSource, uv + dir * (2.0 / 3.0 - 0.5)).rgb);
    vec3 rgbB = rgbA * 0.5 + 0.25 * (
        TEX2D(uSource, uv + dir * -0.5).rgb +
        TEX2D(uSource, uv + dir *  0.5).rgb);

    float lumaB = rgbLuma(min(rgbB, vec3(1.0)));
    if (lumaB < lumaMin || lumaB > lumaMax)
    {
        return rgbA;
    }
    return rgbB;
}

vec3 applyCasSharpen(vec3 center, vec2 uv, float strength)
{
    vec3 n = min(TEX2D(uSource, uv + vec2(0.0, -uTexelSize.y)).rgb, vec3(1.2));
    vec3 s = min(TEX2D(uSource, uv + vec2(0.0,  uTexelSize.y)).rgb, vec3(1.2));
    vec3 e = min(TEX2D(uSource, uv + vec2( uTexelSize.x, 0.0)).rgb, vec3(1.2));
    vec3 w = min(TEX2D(uSource, uv + vec2(-uTexelSize.x, 0.0)).rgb, vec3(1.2));

    vec3 minC = min(center, min(min(n, s), min(e, w)));
    vec3 maxC = max(center, max(max(n, s), max(e, w)));
    vec3 blur = (n + s + e + w) * 0.25;
    vec3 sharpened = center + (center - blur) * (strength * 0.75);
    return clamp(sharpened, minC * 0.96, maxC * 1.04);
}

vec3 applyRadialSpeedBlur(vec3 baseLinear, vec2 uv, float strength)
{
    vec2 fromCenter = uv - vec2(0.5, 0.52);
    float dist = length(fromCenter);
    float edgeMask = smoothstep(0.22, 0.75, dist);
    float amount = strength * edgeMask * 0.028;
    if (amount <= 0.0002)
    {
        return baseLinear;
    }

    vec2 stepVec = fromCenter * amount;
    vec3 accum = baseLinear * 0.34;
    accum += srgbToLinearHdr(TEX2D(uSource, clamp(uv - stepVec * 0.4, 0.0, 1.0)).rgb) * 0.24;
    accum += srgbToLinearHdr(TEX2D(uSource, clamp(uv - stepVec * 0.8, 0.0, 1.0)).rgb) * 0.18;
    accum += srgbToLinearHdr(TEX2D(uSource, clamp(uv - stepVec * 1.2, 0.0, 1.0)).rgb) * 0.14;
    accum += srgbToLinearHdr(TEX2D(uSource, clamp(uv - stepVec * 1.6, 0.0, 1.0)).rgb) * 0.10;
    return accum;
}

vec3 sampleRoadSsr(vec2 uv, float centerD, float ssrStrength, float rainFactor)
{
    /* Road/asphalt sits in lower portion of screen with valid non-HUD, non-sky depth. */
    if (uv.y > 0.56 || centerD <= 0.02 || centerD >= 0.9996)
    {
        return vec3(0.0);
    }

    /* Reconstruct surface slope in linear W space (W = 1 / (1 - depth)):
     * flat road slopes steadily farther away as uv.y increases (wUp > wDown). */
    float wCenter = 1.0 / max(1.0 - centerD, 0.00004);
    float dUp = TEX2D(uDepth, uv + vec2(0.0, uTexelSize.y * 3.0)).r;
    float dDown = TEX2D(uDepth, uv - vec2(0.0, uTexelSize.y * 3.0)).r;
    float wUp = 1.0 / max(1.0 - dUp, 0.00004);
    float wDown = 1.0 / max(1.0 - dDown, 0.00004);
    float relSlope = (wUp - wDown) / max(wCenter, 1.0);
    if (relSlope <= 0.004 || relSlope > 0.45)
    {
        return vec3(0.0);
    }

    /* March upward along mirrored screen space to reflect cars, brake lights, and sky. */
    vec3 reflAccum = vec3(0.0);
    float hitWeight = 0.0;
    for (int stepIdx = 1; stepIdx <= 8; ++stepIdx)
    {
        float t = float(stepIdx) / 8.0;
        vec2 sampleUv = vec2(uv.x, uv.y + t * (0.16 + 0.18 * rainFactor));
        if (sampleUv.y >= 0.96)
        {
            break;
        }
        float sampleD = TEX2D(uDepth, sampleUv).r;
        float sampleW = 1.0 / max(1.0 - sampleD, 0.00004);
        /* Reflect objects at similar or further linear distance (cars, lights, buildings, sky). */
        if (sampleW >= wCenter * 0.88)
        {
            vec3 sampleLin = srgbToLinearHdr(TEX2D(uSource, sampleUv).rgb);
            float w = (1.0 - t * 0.60);
            reflAccum += sampleLin * w;
            hitWeight += w;
        }
    }

    if (hitWeight <= 0.001)
    {
        return vec3(0.0);
    }

    /* Grazing-angle Fresnel: strongest in mid-distance road, soft near bottom edge. */
    float horizonFade = smoothstep(0.56, 0.34, uv.y) * smoothstep(0.02, 0.14, uv.y);
    float wetness = mix(0.24, 0.68, rainFactor);
    return (reflAccum / hitWeight) * (ssrStrength * wetness * horizonFade);
}

vec3 toneMapAcesFilmic(vec3 linearColor, float exposure)
{
    /* Properly calibrated Narkowicz ACES filmic curve in LINEAR light space (0.62 pre-scale). */
    vec3 x = max(linearColor * exposure * 0.62, vec3(0.0));
    vec3 mapped = (x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14);
    return clamp(mapped, 0.0, 1.0);
}

vec3 toneMapReinhardFilmic(vec3 linearColor, float exposure)
{
    vec3 x = max(linearColor * exposure, vec3(0.0));
    return x / (vec3(1.0) + x);
}

void main()
{
    bool inRace = uFlags0.y > 0.5;
    bool hasDepth = uFlags0.z > 0.5;
    bool hasAo = uFlags0.w > 0.5;

    vec3 raw = uFlags0.x > 0.5 ? sampleFxaa(vTexCoord) : TEX2D(uSource, vTexCoord).rgb;

    /* Apply game's F10 brightness gently (modern LCD/OLED calibration: never blow out CRT gamma). */
    float safeGamma = clamp(uGamma, 0.65, 2.3);
    float effectiveGamma = mix(1.0, safeGamma, 0.42);
    vec3 baseSrgb = pow(max(min(raw, vec3(1.0)), vec3(0.0)), vec3(1.0 / effectiveGamma))
                    + max(raw - vec3(1.0), vec3(0.0));

    if (!inRace)
    {
        /* Menus, showroom, and loading screens: razor-sharp true-to-color presentation. */
        vec3 menuCol = clamp(baseSrgb, 0.0, 1.0);
        if (uParams.x > 0.001)
        {
            menuCol = applyCasSharpen(menuCol, vTexCoord, uParams.x * 0.75);
        }
        FRAG_OUT = vec4(menuCol, 1.0);
        return;
    }

    /* Convert race frame into Linear HDR space. */
    vec3 linearCol = srgbToLinearHdr(baseSrgb);

    float centerD = hasDepth ? TEX2D(uDepth, vTexCoord).r : 1.0;

    /* Apply Depth-Buffer SSAO contact shadows on 3D geometry only. */
    if (hasAo && uFlags1.y > 0.001 && centerD > 0.02 && centerD < 0.9999)
    {
        float ao = TEX2D(uAo, vTexCoord).r;
        linearCol *= mix(1.0, ao, uFlags1.y);
    }

    /* Apply Depth-Aware Screen-Space Road Reflections (SSR). */
    if (hasDepth && uFlags1.z > 0.001)
    {
        vec3 ssr = sampleRoadSsr(vTexCoord, centerD, uFlags1.z, uFlags1.w);
        linearCol += ssr;
    }

    /* Apply Speed-Reactive Radial Motion Blur toward screen edges. */
    if (uParams.y > 0.001)
    {
        linearCol = applyRadialSpeedBlur(linearCol, vTexCoord, uParams.y);
    }

    /* Add 3-level progressive linear HDR bloom (selective bright lights only). */
    if (uFlags1.x > 0.001)
    {
        vec3 b0 = TEX2D(uBloom0, vTexCoord).rgb;
        vec3 b1 = TEX2D(uBloom1, vTexCoord).rgb;
        vec3 b2 = TEX2D(uBloom2, vTexCoord).rgb;
        vec3 bloomSum = b0 * 0.45 + b1 * 0.35 + b2 * 0.20;
        linearCol += bloomSum * uFlags1.x;
    }

    /* Filmic Tone Mapping in linear light space. */
    float exposure = clamp(uParams.z, 0.5, 1.8);
    vec3 mappedLinear;
    if (uParams.w > 1.5)
    {
        mappedLinear = toneMapReinhardFilmic(linearCol, exposure);
    }
    else if (uParams.w > 0.5)
    {
        mappedLinear = toneMapAcesFilmic(linearCol, exposure);
    }
    else
    {
        mappedLinear = clamp(linearCol * exposure, 0.0, 1.0);
    }

    /* Subtle saturation richness boost in linear space before sRGB encode. */
    float lum = dot(mappedLinear, vec3(0.2126, 0.7152, 0.0722));
    mappedLinear = mix(vec3(lum), mappedLinear, 1.08);

    /* Subtle cinematic edge vignette during racing. */
    vec2 vigUv = vTexCoord * 2.0 - 1.0;
    float vig = 1.0 - dot(vigUv, vigUv) * 0.085;
    mappedLinear *= clamp(vig, 0.84, 1.0);

    vec3 finalSrgb = linearToSrgb(mappedLinear);

    if (uParams.x > 0.001)
    {
        /* Blend subtle CAS detail without blowing out contrast. */
        vec3 cas = applyCasSharpen(clamp(baseSrgb, 0.0, 1.0), vTexCoord, uParams.x);
        vec3 detail = cas - clamp(baseSrgb, 0.0, 1.0);
        finalSrgb = clamp(finalSrgb + detail * 0.85, 0.0, 1.0);
    }

    FRAG_OUT = vec4(finalSrgb, 1.0);
}
)";

std::string shaderInfoLog(const platform::GlApi& api, GLuint shader)
{
    GLint length = 0;
    api.getShaderiv(shader, GL_INFO_LOG_LENGTH, &length);
    if (length <= 1)
    {
        return {};
    }
    std::vector<char> log(static_cast<std::size_t>(length));
    GLsizei written = 0;
    api.getShaderInfoLog(shader, length, &written, log.data());
    return std::string(log.data(), static_cast<std::size_t>(written));
}

std::string programInfoLog(const platform::GlApi& api, GLuint program)
{
    GLint length = 0;
    api.getProgramiv(program, GL_INFO_LOG_LENGTH, &length);
    if (length <= 1)
    {
        return {};
    }
    std::vector<char> log(static_cast<std::size_t>(length));
    GLsizei written = 0;
    api.getProgramInfoLog(program, length, &written, log.data());
    return std::string(log.data(), static_cast<std::size_t>(written));
}

bool createColorTarget(
    const platform::GlApi& api,
    bool tryFloat,
    std::int32_t width,
    std::int32_t height,
    GLuint& fbo,
    GLuint& tex)
{
    api.genFramebuffers(1, &fbo);
    api.bindFramebuffer(GL_FRAMEBUFFER, fbo);

    api.genTextures(1, &tex);
    api.activeTexture(GL_TEXTURE0);
    api.bindTexture(GL_TEXTURE_2D, tex);
    api.texParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    api.texParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    api.texParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    api.texParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    bool complete = false;
    if (tryFloat)
    {
        api.texImage2D(GL_TEXTURE_2D, 0, static_cast<GLint>(GL_RGBA16F_ENUM), width, height, 0, GL_RGBA, GL_HALF_FLOAT_ENUM, nullptr);
        api.framebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
        complete = api.checkFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    }

    if (!complete)
    {
        api.texImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        api.framebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
        complete = api.checkFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    }

    api.bindTexture(GL_TEXTURE_2D, 0);
    api.bindFramebuffer(GL_FRAMEBUFFER, 0);
    if (!complete)
    {
        api.deleteTextures(1, &tex);
        api.deleteFramebuffers(1, &fbo);
        tex = 0;
        fbo = 0;
    }
    return complete;
}

}

bool PostProcessPipeline::compileShader(GLenum type, const std::string& source, GLuint& shader, std::string& error)
{
    shader = m_api->createShader(type);
    if (shader == 0)
    {
        error = "glCreateShader failed for post-process shader";
        return false;
    }

    const GLchar* code = source.c_str();
    m_api->shaderSource(shader, 1, &code, nullptr);
    m_api->compileShader(shader);

    GLint status = GL_FALSE;
    m_api->getShaderiv(shader, GL_COMPILE_STATUS, &status);
    if (status == GL_FALSE)
    {
        error = "post-process shader compile failed: " + shaderInfoLog(*m_api, shader);
        m_api->deleteShader(shader);
        shader = 0;
        return false;
    }

    return true;
}

bool PostProcessPipeline::linkProgram(GLuint vertexShader, GLuint fragmentShader, GLuint& program, const char* name, std::string& error)
{
    program = m_api->createProgram();
    if (program == 0)
    {
        error = std::string("glCreateProgram failed for ") + name;
        return false;
    }

    m_api->attachShader(program, vertexShader);
    m_api->attachShader(program, fragmentShader);
    m_api->linkProgram(program);

    GLint status = GL_FALSE;
    m_api->getProgramiv(program, GL_LINK_STATUS, &status);
    if (status == GL_FALSE)
    {
        error = std::string("post-process program link failed (") + name + "): " + programInfoLog(*m_api, program);
        m_api->deleteProgram(program);
        program = 0;
        return false;
    }

    return true;
}

bool PostProcessPipeline::initialize(const platform::GlApi& api, platform::GlApiKind kind, std::string& error)
{
    shutdown();
    m_api = &api;
    m_kind = kind;
    m_modernGl = api.majorVersion >= 3;

    if (m_api->uniform2f == nullptr || m_api->uniform4f == nullptr)
    {
        error = "post-process requires glUniform2f and glUniform4f";
        return false;
    }

    const std::string vsPre = vertexPreamble(kind, m_modernGl);
    const std::string fsPre = fragmentPreamble(kind, m_modernGl);

    if (!compileShader(GL_VERTEX_SHADER, vsPre + QUAD_VERTEX_BODY, m_quadVertexShader, error) ||
        !compileShader(GL_FRAGMENT_SHADER, fsPre + BRIGHT_FRAGMENT_BODY, m_brightFragmentShader, error) ||
        !compileShader(GL_FRAGMENT_SHADER, fsPre + BLUR_FRAGMENT_BODY, m_blurFragmentShader, error) ||
        !compileShader(GL_FRAGMENT_SHADER, fsPre + SSAO_FRAGMENT_BODY, m_ssaoFragmentShader, error) ||
        !compileShader(GL_FRAGMENT_SHADER, fsPre + SSAO_BLUR_FRAGMENT_BODY, m_ssaoBlurFragmentShader, error) ||
        !compileShader(GL_FRAGMENT_SHADER, fsPre + COMPOSITE_FRAGMENT_BODY, m_compositeFragmentShader, error))
    {
        shutdown();
        return false;
    }

    if (!linkProgram(m_quadVertexShader, m_brightFragmentShader, m_brightProgram, "bright", error) ||
        !linkProgram(m_quadVertexShader, m_blurFragmentShader, m_blurProgram, "blur", error) ||
        !linkProgram(m_quadVertexShader, m_ssaoFragmentShader, m_ssaoProgram, "ssao", error) ||
        !linkProgram(m_quadVertexShader, m_ssaoBlurFragmentShader, m_ssaoBlurProgram, "ssao_blur", error) ||
        !linkProgram(m_quadVertexShader, m_compositeFragmentShader, m_compositeProgram, "composite", error))
    {
        shutdown();
        return false;
    }

    m_brightPos = m_api->getAttribLocation(m_brightProgram, "aPosition");
    m_brightUv = m_api->getAttribLocation(m_brightProgram, "aTexCoord");
    m_brightSource = m_api->getUniformLocation(m_brightProgram, "uSource");
    m_brightTexelSize = m_api->getUniformLocation(m_brightProgram, "uTexelSize");
    m_brightGamma = m_api->getUniformLocation(m_brightProgram, "uGamma");

    m_blurPos = m_api->getAttribLocation(m_blurProgram, "aPosition");
    m_blurUv = m_api->getAttribLocation(m_blurProgram, "aTexCoord");
    m_blurSource = m_api->getUniformLocation(m_blurProgram, "uSource");
    m_blurDirection = m_api->getUniformLocation(m_blurProgram, "uDirection");

    m_ssaoPos = m_api->getAttribLocation(m_ssaoProgram, "aPosition");
    m_ssaoUv = m_api->getAttribLocation(m_ssaoProgram, "aTexCoord");
    m_ssaoDepth = m_api->getUniformLocation(m_ssaoProgram, "uDepth");
    m_ssaoTexelSize = m_api->getUniformLocation(m_ssaoProgram, "uTexelSize");
    m_ssaoAspect = m_api->getUniformLocation(m_ssaoProgram, "uAspect");

    m_ssaoBlurPos = m_api->getAttribLocation(m_ssaoBlurProgram, "aPosition");
    m_ssaoBlurUv = m_api->getAttribLocation(m_ssaoBlurProgram, "aTexCoord");
    m_ssaoBlurAo = m_api->getUniformLocation(m_ssaoBlurProgram, "uAo");
    m_ssaoBlurDepth = m_api->getUniformLocation(m_ssaoBlurProgram, "uDepth");
    m_ssaoBlurDirection = m_api->getUniformLocation(m_ssaoBlurProgram, "uDirection");

    m_compositePos = m_api->getAttribLocation(m_compositeProgram, "aPosition");
    m_compositeUv = m_api->getAttribLocation(m_compositeProgram, "aTexCoord");
    m_compositeSource = m_api->getUniformLocation(m_compositeProgram, "uSource");
    m_compositeDepth = m_api->getUniformLocation(m_compositeProgram, "uDepth");
    m_compositeAo = m_api->getUniformLocation(m_compositeProgram, "uAo");
    m_compositeBloom0 = m_api->getUniformLocation(m_compositeProgram, "uBloom0");
    m_compositeBloom1 = m_api->getUniformLocation(m_compositeProgram, "uBloom1");
    m_compositeBloom2 = m_api->getUniformLocation(m_compositeProgram, "uBloom2");
    m_compositeTexelSize = m_api->getUniformLocation(m_compositeProgram, "uTexelSize");
    m_compositeFlags0 = m_api->getUniformLocation(m_compositeProgram, "uFlags0");
    m_compositeFlags1 = m_api->getUniformLocation(m_compositeProgram, "uFlags1");
    m_compositeParams = m_api->getUniformLocation(m_compositeProgram, "uParams");
    m_compositeGamma = m_api->getUniformLocation(m_compositeProgram, "uGamma");

    m_initialized = true;
    return true;
}

void PostProcessPipeline::destroyTargets()
{
    if (m_api == nullptr)
    {
        return;
    }

    for (int i = 0; i < BLOOM_MIP_COUNT; ++i)
    {
        if (m_bloomTex[i] != 0) { m_api->deleteTextures(1, &m_bloomTex[i]); m_bloomTex[i] = 0; }
        if (m_bloomFbo[i] != 0) { m_api->deleteFramebuffers(1, &m_bloomFbo[i]); m_bloomFbo[i] = 0; }
        if (m_bloomScratchTex[i] != 0) { m_api->deleteTextures(1, &m_bloomScratchTex[i]); m_bloomScratchTex[i] = 0; }
        if (m_bloomScratchFbo[i] != 0) { m_api->deleteFramebuffers(1, &m_bloomScratchFbo[i]); m_bloomScratchFbo[i] = 0; }
        m_bloomWidths[i] = 0;
        m_bloomHeights[i] = 0;
    }

    for (int i = 0; i < 2; ++i)
    {
        if (m_aoTex[i] != 0) { m_api->deleteTextures(1, &m_aoTex[i]); m_aoTex[i] = 0; }
        if (m_aoFbo[i] != 0) { m_api->deleteFramebuffers(1, &m_aoFbo[i]); m_aoFbo[i] = 0; }
    }

    m_targetSourceWidth = 0;
    m_targetSourceHeight = 0;
}

void PostProcessPipeline::shutdown()
{
    if (m_api != nullptr)
    {
        destroyTargets();

        auto delProg = [&](GLuint& p) {
            if (p != 0) { m_api->deleteProgram(p); p = 0; }
        };
        auto delShader = [&](GLuint& s) {
            if (s != 0) { m_api->deleteShader(s); s = 0; }
        };

        delProg(m_compositeProgram);
        delProg(m_ssaoBlurProgram);
        delProg(m_ssaoProgram);
        delProg(m_blurProgram);
        delProg(m_brightProgram);
        delShader(m_compositeFragmentShader);
        delShader(m_ssaoBlurFragmentShader);
        delShader(m_ssaoFragmentShader);
        delShader(m_blurFragmentShader);
        delShader(m_brightFragmentShader);
        delShader(m_quadVertexShader);
    }

    m_initialized = false;
    m_api = nullptr;
}

bool PostProcessPipeline::resize(std::int32_t width, std::int32_t height)
{
    if (!m_initialized || width <= 0 || height <= 0)
    {
        return false;
    }

    if (width == m_targetSourceWidth && height == m_targetSourceHeight && m_bloomFbo[0] != 0)
    {
        return true;
    }

    destroyTargets();

    const bool tryFloat = m_api->hasFloatTextures;
    std::int32_t w = std::max<std::int32_t>(1, width / 2);
    std::int32_t h = std::max<std::int32_t>(1, height / 2);

    for (int i = 0; i < BLOOM_MIP_COUNT; ++i)
    {
        if (!createColorTarget(*m_api, tryFloat, w, h, m_bloomFbo[i], m_bloomTex[i]) ||
            !createColorTarget(*m_api, tryFloat, w, h, m_bloomScratchFbo[i], m_bloomScratchTex[i]))
        {
            std::fprintf(stderr, "post_process: incomplete bloom mip %d FBO at %dx%d\n", i, w, h);
            destroyTargets();
            return false;
        }
        m_bloomWidths[i] = w;
        m_bloomHeights[i] = h;
        w = std::max<std::int32_t>(1, w / 2);
        h = std::max<std::int32_t>(1, h / 2);
    }

    const std::int32_t aoW = m_bloomWidths[0];
    const std::int32_t aoH = m_bloomHeights[0];
    for (int i = 0; i < 2; ++i)
    {
        if (!createColorTarget(*m_api, false, aoW, aoH, m_aoFbo[i], m_aoTex[i]))
        {
            destroyTargets();
            return false;
        }
    }

    m_targetSourceWidth = width;
    m_targetSourceHeight = height;
    return true;
}

bool PostProcessPipeline::ready() const
{
    return m_initialized;
}

void PostProcessPipeline::drawFullscreenQuad(GLint posLoc, GLint uvLoc)
{
    if (posLoc >= 0)
    {
        m_api->enableVertexAttribArray(static_cast<GLuint>(posLoc));
        m_api->vertexAttribPointer(static_cast<GLuint>(posLoc), 2, GL_FLOAT, GL_FALSE, 0, QUAD_POSITIONS);
    }
    if (uvLoc >= 0)
    {
        m_api->enableVertexAttribArray(static_cast<GLuint>(uvLoc));
        m_api->vertexAttribPointer(static_cast<GLuint>(uvLoc), 2, GL_FLOAT, GL_FALSE, 0, QUAD_UVS);
    }

    m_api->drawArrays(GL_TRIANGLE_STRIP, 0, 4);

    if (posLoc >= 0)
    {
        m_api->disableVertexAttribArray(static_cast<GLuint>(posLoc));
    }
    if (uvLoc >= 0)
    {
        m_api->disableVertexAttribArray(static_cast<GLuint>(uvLoc));
    }
}

void PostProcessPipeline::execute(
    GLuint sourceTexture,
    GLuint depthTexture,
    std::int32_t sourceWidth,
    std::int32_t sourceHeight,
    std::int32_t viewportX,
    std::int32_t viewportY,
    std::int32_t viewportWidth,
    std::int32_t viewportHeight,
    const PostProcessSettings& settings)
{
    if (!m_initialized || sourceTexture == 0 || sourceWidth <= 0 || sourceHeight <= 0)
    {
        return;
    }

    const bool targetsOk = resize(sourceWidth, sourceHeight);
    const bool hasDepth = depthTexture != 0;

    /* Pass 1: Half-res Depth-Buffer SSAO + Edge-Preserving Blur (race only). */
    bool aoReady = false;
    if (settings.inRace && settings.ssao && settings.ssaoIntensity > 0.001F && hasDepth && targetsOk)
    {
        aoReady = true;
        const std::int32_t aoW = m_bloomWidths[0];
        const std::int32_t aoH = m_bloomHeights[0];

        m_api->bindFramebuffer(GL_FRAMEBUFFER, m_aoFbo[0]);
        m_api->viewport(0, 0, aoW, aoH);
        m_api->scissor(0, 0, aoW, aoH);
        m_api->useProgram(m_ssaoProgram);
        m_api->activeTexture(GL_TEXTURE0);
        m_api->bindTexture(GL_TEXTURE_2D, depthTexture);
        m_api->uniform1i(m_ssaoDepth, 0);
        m_api->uniform2f(m_ssaoTexelSize, 1.0F / static_cast<float>(aoW), 1.0F / static_cast<float>(aoH));
        if (m_ssaoAspect >= 0)
        {
            m_api->uniform1f(m_ssaoAspect, static_cast<float>(sourceWidth) / static_cast<float>(sourceHeight));
        }
        drawFullscreenQuad(m_ssaoPos, m_ssaoUv);

        /* Horizontal edge-aware blur: aoFbo[0] -> aoFbo[1]. */
        m_api->bindFramebuffer(GL_FRAMEBUFFER, m_aoFbo[1]);
        m_api->useProgram(m_ssaoBlurProgram);
        m_api->activeTexture(GL_TEXTURE0);
        m_api->bindTexture(GL_TEXTURE_2D, m_aoTex[0]);
        m_api->uniform1i(m_ssaoBlurAo, 0);
        m_api->activeTexture(GL_TEXTURE1);
        m_api->bindTexture(GL_TEXTURE_2D, depthTexture);
        m_api->uniform1i(m_ssaoBlurDepth, 1);
        m_api->uniform2f(m_ssaoBlurDirection, 1.0F / static_cast<float>(aoW), 0.0F);
        drawFullscreenQuad(m_ssaoBlurPos, m_ssaoBlurUv);

        /* Vertical edge-aware blur: aoFbo[1] -> aoFbo[0]. */
        m_api->bindFramebuffer(GL_FRAMEBUFFER, m_aoFbo[0]);
        m_api->activeTexture(GL_TEXTURE0);
        m_api->bindTexture(GL_TEXTURE_2D, m_aoTex[1]);
        m_api->uniform2f(m_ssaoBlurDirection, 0.0F, 1.0F / static_cast<float>(aoH));
        drawFullscreenQuad(m_ssaoBlurPos, m_ssaoBlurUv);
    }

    /* Pass 2: 3-Level Progressive Linear HDR Bloom Pyramid (race only). */
    bool bloomReady = false;
    if (settings.inRace && settings.bloom && settings.bloomIntensity > 0.001F && targetsOk)
    {
        bloomReady = true;

        /* Level 0 bright extract from sourceTexture into m_bloomFbo[0]. */
        m_api->bindFramebuffer(GL_FRAMEBUFFER, m_bloomFbo[0]);
        m_api->viewport(0, 0, m_bloomWidths[0], m_bloomHeights[0]);
        m_api->scissor(0, 0, m_bloomWidths[0], m_bloomHeights[0]);
        m_api->useProgram(m_brightProgram);
        m_api->activeTexture(GL_TEXTURE0);
        m_api->bindTexture(GL_TEXTURE_2D, sourceTexture);
        m_api->uniform1i(m_brightSource, 0);
        m_api->uniform2f(m_brightTexelSize, 1.0F / static_cast<float>(sourceWidth), 1.0F / static_cast<float>(sourceHeight));
        m_api->uniform1f(m_brightGamma, settings.gamma);
        drawFullscreenQuad(m_brightPos, m_brightUv);

        /* Blur each mip level and downsample into the next. */
        m_api->useProgram(m_blurProgram);
        m_api->uniform1i(m_blurSource, 0);
        for (int i = 0; i < BLOOM_MIP_COUNT; ++i)
        {
            const std::int32_t mw = m_bloomWidths[i];
            const std::int32_t mh = m_bloomHeights[i];
            m_api->viewport(0, 0, mw, mh);
            m_api->scissor(0, 0, mw, mh);

            if (i > 0)
            {
                /* Downsample from previous mip into m_bloomFbo[i] with horizontal blur. */
                m_api->bindFramebuffer(GL_FRAMEBUFFER, m_bloomScratchFbo[i]);
                m_api->bindTexture(GL_TEXTURE_2D, m_bloomTex[i - 1]);
                m_api->uniform2f(m_blurDirection, 1.0F / static_cast<float>(m_bloomWidths[i - 1]), 0.0F);
                drawFullscreenQuad(m_blurPos, m_blurUv);

                m_api->bindFramebuffer(GL_FRAMEBUFFER, m_bloomFbo[i]);
                m_api->bindTexture(GL_TEXTURE_2D, m_bloomScratchTex[i]);
                m_api->uniform2f(m_blurDirection, 0.0F, 1.0F / static_cast<float>(mh));
                drawFullscreenQuad(m_blurPos, m_blurUv);
            }
            else
            {
                m_api->bindFramebuffer(GL_FRAMEBUFFER, m_bloomScratchFbo[0]);
                m_api->bindTexture(GL_TEXTURE_2D, m_bloomTex[0]);
                m_api->uniform2f(m_blurDirection, 1.0F / static_cast<float>(mw), 0.0F);
                drawFullscreenQuad(m_blurPos, m_blurUv);

                m_api->bindFramebuffer(GL_FRAMEBUFFER, m_bloomFbo[0]);
                m_api->bindTexture(GL_TEXTURE_2D, m_bloomScratchTex[0]);
                m_api->uniform2f(m_blurDirection, 0.0F, 1.0F / static_cast<float>(mh));
                drawFullscreenQuad(m_blurPos, m_blurUv);
            }
        }
    }

    /* Pass 3: Final Next-Gen Filmic Composite to screen. */
    m_api->bindFramebuffer(GL_FRAMEBUFFER, 0);
    m_api->viewport(viewportX, viewportY, viewportWidth, viewportHeight);
    m_api->scissor(viewportX, viewportY, viewportWidth, viewportHeight);

    m_api->useProgram(m_compositeProgram);

    m_api->activeTexture(GL_TEXTURE0);
    m_api->bindTexture(GL_TEXTURE_2D, sourceTexture);
    m_api->uniform1i(m_compositeSource, 0);

    m_api->activeTexture(GL_TEXTURE1);
    m_api->bindTexture(GL_TEXTURE_2D, hasDepth ? depthTexture : sourceTexture);
    m_api->uniform1i(m_compositeDepth, 1);

    m_api->activeTexture(GL_TEXTURE2);
    m_api->bindTexture(GL_TEXTURE_2D, aoReady ? m_aoTex[0] : sourceTexture);
    m_api->uniform1i(m_compositeAo, 2);

    m_api->activeTexture(GL_TEXTURE3);
    m_api->bindTexture(GL_TEXTURE_2D, bloomReady ? m_bloomTex[0] : sourceTexture);
    m_api->uniform1i(m_compositeBloom0, 3);

    m_api->activeTexture(GL_TEXTURE4);
    m_api->bindTexture(GL_TEXTURE_2D, bloomReady ? m_bloomTex[1] : sourceTexture);
    m_api->uniform1i(m_compositeBloom1, 4);

    m_api->activeTexture(GL_TEXTURE5);
    m_api->bindTexture(GL_TEXTURE_2D, bloomReady ? m_bloomTex[2] : sourceTexture);
    m_api->uniform1i(m_compositeBloom2, 5);

    m_api->uniform2f(
        m_compositeTexelSize,
        1.0F / static_cast<float>(sourceWidth),
        1.0F / static_cast<float>(sourceHeight));
    m_api->uniform4f(
        m_compositeFlags0,
        settings.fxaa ? 1.0F : 0.0F,
        settings.inRace ? 1.0F : 0.0F,
        hasDepth ? 1.0F : 0.0F,
        aoReady ? 1.0F : 0.0F);
    m_api->uniform4f(
        m_compositeFlags1,
        bloomReady ? settings.bloomIntensity : 0.0F,
        aoReady ? settings.ssaoIntensity : 0.0F,
        (settings.inRace && settings.ssr && hasDepth) ? settings.ssrIntensity : 0.0F,
        settings.rainEnabled ? 1.0F : 0.0F);
    const float motionStrength = (settings.inRace && settings.motionBlur)
                                     ? (settings.motionBlurIntensity * std::clamp(settings.speedFactor, 0.0F, 1.0F))
                                     : 0.0F;
    m_api->uniform4f(
        m_compositeParams,
        settings.sharpen ? settings.sharpenIntensity : 0.0F,
        motionStrength,
        settings.exposure,
        static_cast<float>(settings.toneMappingMode));
    m_api->uniform1f(m_compositeGamma, settings.gamma);

    drawFullscreenQuad(m_compositePos, m_compositeUv);

    for (int unit = 5; unit >= 0; --unit)
    {
        m_api->activeTexture(static_cast<GLenum>(GL_TEXTURE0) + static_cast<GLenum>(unit));
        m_api->bindTexture(GL_TEXTURE_2D, 0);
    }
}

}
