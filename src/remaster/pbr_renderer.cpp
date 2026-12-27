#include "remaster/pbr_renderer.hpp"

#include "remaster/loaders/geo_loader.hpp"
#include "remaster/loaders/gltf_loader.hpp"
#include "remaster/loaders/trk_loader.hpp"
#include "win32/path.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <filesystem>
#include <numbers>
#include <string>
#include <system_error>
#include <vector>

#ifndef GL_TEXTURE_MAX_ANISOTROPY_EXT
#define GL_TEXTURE_MAX_ANISOTROPY_EXT 0x84FE
#endif

namespace nfs::remaster {

namespace {

const char* shaderPreamble(platform::GlApiKind kind)
{
    return kind == platform::GlApiKind::Es ? "precision highp float;\n" : "#version 110\n";
}

constexpr float SKY_QUAD[4][2] = {
    {-1.0F, +1.0F},
    {-1.0F, -1.0F},
    {+1.0F, +1.0F},
    {+1.0F, -1.0F},
};

constexpr std::array<float, PbrRenderer::CSM_NUM_CASCADES> CSM_SPLIT_DISTANCES = {22.0F, 65.0F, 180.0F};
constexpr std::array<float, PbrRenderer::CSM_NUM_CASCADES> CSM_ORTHO_RADIUS = {16.0F, 48.0F, 128.0F};
constexpr std::array<float, PbrRenderer::CSM_NUM_CASCADES> CSM_FORWARD_OFFSET = {10.0F, 38.0F, 104.0F};
constexpr std::array<float, PbrRenderer::CSM_NUM_CASCADES> CSM_LIGHT_DISTANCE = {60.0F, 95.0F, 160.0F};
constexpr std::array<float, PbrRenderer::CSM_NUM_CASCADES> CSM_LIGHT_FAR = {160.0F, 240.0F, 380.0F};

const char* SKY_VS_BODY = R"(
attribute vec2 aPosition;
varying vec2 vNdc;

void main()
{
    vNdc = aPosition;
    gl_Position = vec4(aPosition, 0.999, 1.0);
}
)";

/* OpenNFS-inspired Dynamic Procedural Skydome (adapted from OpenNFS SkydomeShader.frag, MIT):
 * - World-space ray reconstruction aligned with camera orientation & FOV
 * - Sun-side vs anti-sun atmospheric horizon scattering + solar disc & Mie halo
 * - 2-layer animated drifting FBM cumulus clouds with rain/storm weather blending
 * - Nighttime lunar disc & 3D-hashed procedural twinkling starfield */
const char* SKY_FS_BODY = R"(
varying vec2 vNdc;

uniform vec3 uSkyTop;
uniform vec3 uSkyHorizon;
uniform vec3 uSunDir;
uniform vec3 uCamRight;
uniform vec3 uCamUp;
uniform vec3 uCamForward;
uniform vec4 uSkyParams; /* x=aspect, y=tanHalfFov, z=timeSeconds, w=weatherCloudFactor */
uniform float uNightFactor;

float hash21(vec2 p)
{
    p = fract(p * vec2(127.1, 311.7));
    p += dot(p, p + 34.53);
    return fract(p.x * p.y);
}

float valueNoise(vec2 p)
{
    vec2 i = floor(p);
    vec2 f = fract(p);
    vec2 u = f * f * (3.0 - 2.0 * f);
    float a = hash21(i);
    float b = hash21(i + vec2(1.0, 0.0));
    float c = hash21(i + vec2(0.0, 1.0));
    float d = hash21(i + vec2(1.0, 1.0));
    return mix(mix(a, b, u.x), mix(c, d, u.x), u.y);
}

float cloudFbm(vec2 p)
{
    float v = 0.0;
    float amp = 0.5;
    for (int i = 0; i < 4; ++i)
    {
        v += amp * valueNoise(p);
        p = p * 2.03 + vec2(17.1, 31.7);
        amp *= 0.5;
    }
    return v;
}

float hash31(vec3 p)
{
    vec3 q = fract(p * vec3(443.8975, 397.2973, 491.1871));
    q += dot(q, q.yzx + 19.19);
    return fract((q.x + q.y) * q.z);
}

/* OpenNFS SkydomeShader.frag 3D-hashed twinkling starfield (GLSL 110 / GLES 2.0 safe). */
float sampleStars(vec3 dir, float timeSec)
{
    if (dir.y < 0.03)
    {
        return 0.0;
    }
    vec3 grid = dir * 190.0;
    vec3 cell = floor(grid + 0.5);
    vec3 delta = grid - cell;
    float dist2 = dot(delta, delta);
    float rnd = hash31(cell);
    float starMask = smoothstep(0.968, 0.998, rnd);
    float spot = smoothstep(0.22, 0.01, dist2);
    float twinkle = 0.65 + 0.35 * sin(timeSec * (1.8 + rnd * 4.0) + rnd * 62.83);
    float horizonFade = smoothstep(0.03, 0.25, dir.y);
    return starMask * spot * twinkle * horizonFade;
}

void main()
{
    vec3 rayDir = normalize(
        uCamForward +
        uCamRight * (vNdc.x * uSkyParams.x * uSkyParams.y) +
        uCamUp * (vNdc.y * uSkyParams.y));

    vec3 sunDir = normalize(uSunDir);
    float weather = clamp(uSkyParams.w, 0.0, 1.0);
    float night = clamp(uNightFactor, 0.0, 1.0);
    float dayWeight = 1.0 - night;
    float timeSec = uSkyParams.z;

    float elev = clamp(rayDir.y, 0.0, 1.0);
    float sunCos = dot(rayDir, sunDir);
    float sunSide = clamp(sunCos * 0.5 + 0.5, 0.0, 1.0);

    /* Atmospheric gradient with warm sun-azimuth scattering & storm desaturation. */
    vec3 zenithCol = mix(uSkyTop, vec3(0.24, 0.28, 0.34), weather * 0.65 * dayWeight);
    vec3 horizonCol = mix(uSkyHorizon, vec3(0.42, 0.46, 0.50), weather * 0.68 * dayWeight);
    horizonCol = mix(horizonCol, horizonCol + vec3(0.14, 0.08, 0.02) * dayWeight, pow(sunSide, 3.0) * (1.0 - weather * 0.7));

    vec3 sky = mix(horizonCol, zenithCol, pow(elev, 0.55));
    if (rayDir.y < 0.0)
    {
        vec3 groundHaze = mix(horizonCol * 0.55, vec3(0.04, 0.05, 0.07), clamp(-rayDir.y * 3.0, 0.0, 1.0));
        sky = groundHaze;
    }

    /* Daytime sun disc + Mie atmospheric scatter. */
    if (dayWeight > 0.01)
    {
        float sunGlow = pow(max(sunCos, 0.0), 14.0) * 0.28 + pow(max(sunCos, 0.0), 110.0) * 0.65;
        float sunDisc = smoothstep(0.9986, 0.9994, sunCos) * 2.2;
        float clearFactor = 1.0 - weather * 0.80;
        sky += vec3(1.0, 0.93, 0.78) * (sunGlow + sunDisc) * dayWeight * clearFactor;
    }

    /* Nighttime moon & twinkling procedural stars. */
    float cloudMask = 0.0;
    if (rayDir.y > 0.01)
    {
        vec2 domeUv = rayDir.xz / (rayDir.y + 0.22);
        vec2 drift1 = vec2(timeSec * 0.014, timeSec * 0.007);
        vec2 drift2 = vec2(-timeSec * 0.021, timeSec * 0.011);

        float layer1 = cloudFbm(domeUv * 1.15 + drift1);
        float layer2 = cloudFbm(domeUv * 2.45 + drift2 + vec2(layer1 * 0.45));
        float rawCloud = mix(layer1, layer2, 0.42);

        float lowThresh = mix(0.50, 0.30, weather);
        float highThresh = mix(0.78, 0.62, weather);
        cloudMask = smoothstep(lowThresh, highThresh, rawCloud);
        cloudMask *= smoothstep(0.01, 0.22, rayDir.y);

        vec3 dayCloudLit = mix(vec3(0.98, 0.97, 0.95), vec3(0.55, 0.58, 0.62), weather);
        vec3 dayCloudShadow = mix(vec3(0.56, 0.64, 0.76), vec3(0.24, 0.27, 0.32), weather);
        float cloudLight = clamp(0.45 + 0.55 * sunSide - layer2 * 0.35, 0.0, 1.0);
        vec3 cloudColDay = mix(dayCloudShadow, dayCloudLit, cloudLight);
        vec3 cloudColNight = mix(vec3(0.04, 0.06, 0.11), vec3(0.14, 0.17, 0.24), cloudLight);
        vec3 cloudCol = mix(cloudColDay, cloudColNight, night);

        /* Subtle silver lining near sun direction on cloud edges. */
        float silverLining = pow(max(sunCos, 0.0), 10.0) * (1.0 - cloudMask) * cloudMask * 2.2 * dayWeight * (1.0 - weather * 0.6);
        cloudCol += vec3(1.0, 0.92, 0.78) * silverLining;

        sky = mix(sky, cloudCol, cloudMask * mix(0.82, 0.94, weather));
    }

    if (night > 0.01)
    {
        vec3 moonDir = normalize(vec3(-sunDir.x, max(abs(sunDir.y), 0.38), -sunDir.z));
        float moonCos = dot(rayDir, moonDir);
        float moonHalo = pow(max(moonCos, 0.0), 36.0) * 0.24;
        float moonDisc = smoothstep(0.9988, 0.9994, moonCos) * 1.15;
        float visibility = (1.0 - cloudMask * 0.85) * (1.0 - weather * 0.75);
        sky += vec3(0.76, 0.84, 0.98) * (moonHalo + moonDisc) * night * visibility;

        float stars = sampleStars(rayDir, timeSec);
        sky += vec3(0.86, 0.91, 1.0) * stars * night * visibility * 1.1;
    }

    gl_FragColor = vec4(sky, 1.0);
}
)";

const char* SHADOW_VS_BODY = R"(
attribute vec3 aPosition;
uniform mat4 uLightMvp;

void main()
{
    gl_Position = uLightMvp * vec4(aPosition, 1.0);
}
)";

const char* SHADOW_FS_BODY = R"(
void main()
{
    /* Pack 16-bit depth into RG channels for portable GL2/GLES2 shadow cascades. */
    float z = clamp(gl_FragCoord.z, 0.0, 1.0);
    float hi = floor(z * 255.0) / 255.0;
    float lo = fract(z * 255.0);
    gl_FragColor = vec4(hi, lo, 0.0, 1.0);
}
)";

const char* PBR_VS_BODY = R"(
attribute vec3 aPosition;
attribute vec3 aNormal;
attribute vec2 aTexCoord;
attribute vec4 aColor;

varying vec4 vWorldPosDepth; /* xyz = worldPos, w = positive view-space depth */
varying vec3 vNormal;
varying vec2 vTexCoord;
varying vec4 vColor;
varying vec3 vLightSpacePos0;
varying vec3 vLightSpacePos1;
varying vec3 vLightSpacePos2;

uniform mat4 uModel;
uniform mat4 uViewProj;
uniform mat4 uLightSpace0;
uniform mat4 uLightSpace1;
uniform mat4 uLightSpace2;

void main()
{
    vec4 worldPos = uModel * vec4(aPosition, 1.0);
    vec4 clipPos = uViewProj * worldPos;
    vWorldPosDepth = vec4(worldPos.xyz, clipPos.w);
    vNormal = normalize((uModel * vec4(aNormal, 0.0)).xyz);
    vTexCoord = aTexCoord;
    vColor = aColor;
    vLightSpacePos0 = (uLightSpace0 * worldPos).xyz;
    vLightSpacePos1 = (uLightSpace1 * worldPos).xyz;
    vLightSpacePos2 = (uLightSpace2 * worldPos).xyz;
    gl_Position = clipPos;
}
)";

/* Modern PBR Fragment Shader with OpenNFS (MIT) upgrades:
 * - 3-Cascade Directional Shadow Maps with smooth cascade blending (TrackShader.frag)
 * - EA QFS/FSH albedo texture lookup + NFS2 CarMaterials alpha-channel paint masks
 * - Dual-cone vehicle headlight spotlights with inner/outer cutoff & quadratic attenuation
 * - Cook-Torrance GGX + automotive clearcoat + wet-asphalt rain response */
const char* PBR_FS_BODY = R"(
varying vec4 vWorldPosDepth;
varying vec3 vNormal;
varying vec2 vTexCoord;
varying vec4 vColor;
varying vec3 vLightSpacePos0;
varying vec3 vLightSpacePos1;
varying vec3 vLightSpacePos2;

uniform vec3 uCameraPos;
uniform vec3 uSunDir;
uniform vec3 uSunColor;
uniform vec3 uSkyTop;
uniform vec3 uSkyHorizon;
uniform vec4 uBaseColor;
uniform vec4 uSecondaryColor;
uniform vec4 uMaterialParams; /* x=metallic, y=roughness, z=clearcoat, w=clearcoatRoughness */
uniform float uMaterialTag;   /* 8 = Asphalt, 9 = Terrain */
uniform vec3 uEmissive;
uniform vec3 uFogColor;
uniform vec4 uFogParams;      /* x=fogEnabled, y=fogDensity, z=rainWetness, w=nightFactor */
uniform vec3 uHeadlightPosL;
uniform vec3 uHeadlightPosR;
uniform vec3 uHeadlightDir;
uniform float uHeadlightIntensity;
uniform sampler2D uAlbedoMap;
uniform vec4 uTextureParams;  /* x=hasAlbedoMap, y=usesNfs2PaintMask, z=0, w=0 */
uniform sampler2D uShadowMap0;
uniform sampler2D uShadowMap1;
uniform sampler2D uShadowMap2;
uniform vec3 uCascadeSplits;
uniform float uHasShadowMap;

const float PI = 3.14159265;

float hash21(vec2 p)
{
    p = fract(p * vec2(123.34, 456.21));
    p += dot(p, p + 45.32);
    return fract(p.x * p.y);
}

float distributionGgx(vec3 n, vec3 h, float roughness)
{
    float a = roughness * roughness;
    float a2 = a * a;
    float ndoth = max(dot(n, h), 0.0);
    float denom = (ndoth * ndoth * (a2 - 1.0) + 1.0);
    return a2 / max(PI * denom * denom, 0.0001);
}

float geometrySchlickGgx(float ndotv, float roughness)
{
    float r = roughness + 1.0;
    float k = (r * r) / 8.0;
    return ndotv / max(ndotv * (1.0 - k) + k, 0.0001);
}

float geometrySmith(vec3 n, vec3 v, vec3 l, float roughness)
{
    return geometrySchlickGgx(max(dot(n, v), 0.0), roughness) *
           geometrySchlickGgx(max(dot(n, l), 0.0), roughness);
}

vec3 fresnelSchlick(float cosTheta, vec3 f0)
{
    return f0 + (vec3(1.0) - f0) * pow(clamp(1.0 - cosTheta, 0.0, 1.0), 5.0);
}

vec3 sampleProceduralIbl(vec3 dir, float roughness)
{
    float up = clamp(dir.y * 0.5 + 0.5, 0.0, 1.0);
    vec3 sky = mix(uSkyHorizon, uSkyTop, pow(up, 0.6));
    vec3 ground = mix(uSkyHorizon * 0.25, vec3(0.06, 0.06, 0.07), clamp(-dir.y, 0.0, 1.0));
    vec3 env = dir.y >= 0.0 ? sky : ground;
    float sunSpec = pow(max(dot(dir, normalize(uSunDir)), 0.0), mix(96.0, 6.0, roughness));
    return env + uSunColor * sunSpec * (1.0 - roughness * 0.7);
}

float unpackShadowDepth(vec2 rg)
{
    return rg.x + rg.y / 255.0;
}

float sampleShadowCascade(sampler2D shadowTex, vec3 lightNdc, float bias)
{
    vec3 proj = lightNdc * 0.5 + 0.5;
    if (proj.z > 1.0 || proj.x < 0.0 || proj.x > 1.0 || proj.y < 0.0 || proj.y > 1.0)
    {
        return 1.0;
    }
    float shadow = 0.0;
    float texel = 1.0 / 1024.0;
    for (int x = -1; x <= 1; ++x)
    {
        for (int y = -1; y <= 1; ++y)
        {
            vec2 sampleRg = texture2D(shadowTex, proj.xy + vec2(float(x), float(y)) * texel).rg;
            float depth = unpackShadowDepth(sampleRg);
            shadow += (proj.z - bias > depth) ? 0.26 : 1.0;
        }
    }
    return shadow / 9.0;
}

/* OpenNFS TrackShader.frag ShadowCalculationWithBlending adapted for 3 portable cascades. */
float computeCsmShadow(float viewDepth, vec3 n, vec3 l)
{
    if (uHasShadowMap < 0.5 || viewDepth >= uCascadeSplits.z)
    {
        return 1.0;
    }

    float slope = 1.0 - max(dot(n, l), 0.0);
    float b0 = max(0.0030 * slope, 0.0011);
    float b1 = max(0.0048 * slope, 0.0019);
    float b2 = max(0.0072 * slope, 0.0029);

    float shadow = 1.0;
    if (viewDepth < uCascadeSplits.x)
    {
        shadow = sampleShadowCascade(uShadowMap0, vLightSpacePos0, b0);
        float blendBand = 4.5;
        if (viewDepth > uCascadeSplits.x - blendBand)
        {
            float t = clamp((viewDepth - (uCascadeSplits.x - blendBand)) / blendBand, 0.0, 1.0);
            float nextShadow = sampleShadowCascade(uShadowMap1, vLightSpacePos1, b1);
            shadow = mix(shadow, nextShadow, t);
        }
    }
    else if (viewDepth < uCascadeSplits.y)
    {
        shadow = sampleShadowCascade(uShadowMap1, vLightSpacePos1, b1);
        float blendBand = 10.0;
        if (viewDepth > uCascadeSplits.y - blendBand)
        {
            float t = clamp((viewDepth - (uCascadeSplits.y - blendBand)) / blendBand, 0.0, 1.0);
            float nextShadow = sampleShadowCascade(uShadowMap2, vLightSpacePos2, b2);
            shadow = mix(shadow, nextShadow, t);
        }
    }
    else
    {
        shadow = sampleShadowCascade(uShadowMap2, vLightSpacePos2, b2);
        float fadeStart = uCascadeSplits.z - 25.0;
        if (viewDepth > fadeStart)
        {
            float t = clamp((viewDepth - fadeStart) / 25.0, 0.0, 1.0);
            shadow = mix(shadow, 1.0, t);
        }
    }
    return shadow;
}

/* OpenNFS TrackShader.frag HeadlightContribution adapted for twin automotive spotlights. */
vec3 computeSpotlight(vec3 lightPos, vec3 spotDir, vec3 worldPos, vec3 n, vec3 v, vec3 albedo, float roughness)
{
    vec3 toLight = lightPos - worldPos;
    float dist = length(toLight);
    vec3 lDir = toLight / max(dist, 0.001);
    float theta = dot(-lDir, spotDir);
    float cone = smoothstep(0.875, 0.970, theta);
    if (cone <= 0.001)
    {
        return vec3(0.0);
    }
    float atten = 1.0 / (1.0 + 0.028 * dist + 0.0042 * dist * dist);
    float diff = max(dot(n, lDir), 0.0);
    vec3 halfVec = normalize(lDir + v);
    float specPow = mix(64.0, 8.0, roughness);
    float spec = pow(max(dot(n, halfVec), 0.0), specPow) * (1.0 - roughness * 0.75) * 0.45;
    vec3 beamColor = vec3(1.0, 0.95, 0.84);
    return (albedo * diff + vec3(spec)) * beamColor * (cone * atten * 3.8);
}

void main()
{
    vec3 worldPos = vWorldPosDepth.xyz;
    float viewDepth = max(vWorldPosDepth.w, 0.0);

    vec3 n = normalize(vNormal);
    vec3 v = normalize(uCameraPos - worldPos);
    vec3 l = normalize(uSunDir);
    vec3 h = normalize(v + l);

    vec3 albedo = uBaseColor.rgb * vColor.rgb;
    float outAlpha = uBaseColor.a;
    float metallic = clamp(uMaterialParams.x, 0.0, 1.0);
    float roughness = clamp(uMaterialParams.y, 0.04, 1.0);
    float clearcoat = clamp(uMaterialParams.z, 0.0, 1.0);
    float clearcoatRoughness = clamp(uMaterialParams.w, 0.02, 1.0);

    /* Authentic EA QFS/FSH albedo texture & OpenNFS CarMaterials alpha paint masks. */
    if (uTextureParams.x > 0.5)
    {
        vec4 texCol = texture2D(uAlbedoMap, vTexCoord);
        if (texCol.a < 0.08)
        {
            discard;
        }
        if (uTextureParams.y > 0.5)
        {
            /* NFS2 CarMaterials alpha channels:
             * ~0.50 (128/255) = primary metallic clearcoat car paint
             * ~0.75 (192/255) = secondary trim/stripe paint
             *  1.00 (255/255) = baked car art (badges, lights, grilles, vents) */
            if (texCol.a > 0.38 && texCol.a < 0.62)
            {
                albedo = texCol.rgb * uBaseColor.rgb * 1.35;
            }
            else if (texCol.a >= 0.62 && texCol.a < 0.86)
            {
                albedo = texCol.rgb * uSecondaryColor.rgb * 1.25;
                clearcoat *= 0.45;
            }
            else
            {
                albedo = texCol.rgb * vColor.rgb;
                metallic *= 0.25;
                clearcoat *= 0.30;
            }
        }
        else
        {
            albedo = texCol.rgb * uBaseColor.rgb * vColor.rgb;
            outAlpha *= texCol.a;
        }
    }

    /* Procedural asphalt grain & fallback lane markings when untextured (tag == 8). */
    if (abs(uMaterialTag - 8.0) < 0.5)
    {
        float grain = hash21(floor(worldPos.xz * 12.0));
        albedo *= mix(0.90, 1.10, grain);
        roughness = clamp(roughness + (grain - 0.5) * 0.14, 0.12, 0.95);

        if (uTextureParams.x < 0.5)
        {
            float centerDist = abs(vTexCoord.x - 0.5);
            float dash = step(0.45, fract(vTexCoord.y * 1.4));
            if (centerDist < 0.018 && dash > 0.5)
            {
                albedo = vec3(0.92, 0.76, 0.18);
                roughness = 0.55;
            }
            else if (vTexCoord.x < 0.045 || vTexCoord.x > 0.955)
            {
                albedo = vec3(0.88, 0.88, 0.86);
                roughness = 0.55;
            }
        }
    }
    /* Subtle organic variation for terrain shoulders (tag == 9). */
    else if (abs(uMaterialTag - 9.0) < 0.5)
    {
        float patchNoise = hash21(floor(worldPos.xz * 0.8));
        albedo *= mix(0.86, 1.14, patchNoise);
    }

    /* Wet-asphalt rain response: lower roughness and darker wet albedo. */
    if (uFogParams.z > 0.01 && metallic < 0.1)
    {
        roughness = mix(roughness, 0.12, uFogParams.z * 0.80);
        albedo *= mix(1.0, 0.70, uFogParams.z * 0.55);
    }

    vec3 f0 = mix(vec3(0.04), albedo, metallic);
    float ndotl = max(dot(n, l), 0.0);
    float ndotv = max(dot(n, v), 0.001);

    /* Cook-Torrance specular + Lambertian diffuse for sun light. */
    float ndf = distributionGgx(n, h, roughness);
    float g = geometrySmith(n, v, l, roughness);
    vec3 f = fresnelSchlick(max(dot(h, v), 0.0), f0);
    vec3 spec = (ndf * g * f) / max(4.0 * ndotv * ndotl, 0.001);
    vec3 kD = (vec3(1.0) - f) * (1.0 - metallic);
    float shadow = computeCsmShadow(viewDepth, n, l);
    vec3 sunRadiance = uSunColor * mix(2.4, 0.35, uFogParams.w);
    vec3 color = (kD * albedo / PI + spec) * sunRadiance * ndotl * shadow;

    /* Clearcoat specular lobe (glossy automotive paint & glass). */
    if (clearcoat > 0.01)
    {
        float ccD = distributionGgx(n, h, clearcoatRoughness);
        float ccG = geometrySmith(n, v, l, clearcoatRoughness);
        vec3 ccF = fresnelSchlick(max(dot(h, v), 0.0), vec3(0.04));
        vec3 ccSpec = (ccD * ccG * ccF) / max(4.0 * ndotv * ndotl, 0.001);
        color += ccSpec * sunRadiance * ndotl * clearcoat * shadow;
    }

    /* Dual-cone dynamic car headlights (left & right emitters). */
    if (uHeadlightIntensity > 0.01)
    {
        vec3 spotDir = normalize(uHeadlightDir);
        vec3 hl = computeSpotlight(uHeadlightPosL, spotDir, worldPos, n, v, albedo, roughness) +
                  computeSpotlight(uHeadlightPosR, spotDir, worldPos, n, v, albedo, roughness);
        color += hl * uHeadlightIntensity;
    }

    /* Procedural IBL ambient + environment reflection. */
    vec3 reflDir = reflect(-v, n);
    vec3 envDiffuse = sampleProceduralIbl(n, 0.95) * albedo * (1.0 - metallic) * 0.42;
    vec3 envSpec = sampleProceduralIbl(reflDir, roughness) * fresnelSchlick(ndotv, f0) * (1.0 - roughness * 0.65);
    if (clearcoat > 0.01)
    {
        envSpec += sampleProceduralIbl(reflDir, clearcoatRoughness) * fresnelSchlick(ndotv, vec3(0.04)) * clearcoat * 0.85;
    }
    color += envDiffuse + envSpec + uEmissive;

    /* Exponential atmospheric distance fog. */
    if (uFogParams.x > 0.5)
    {
        float dist = length(uCameraPos - worldPos);
        float fogFactor = clamp(exp(-dist * uFogParams.y), 0.0, 1.0);
        color = mix(uFogColor, color, fogFactor);
    }

    gl_FragColor = vec4(color, outAlpha);
}
)";

std::string shaderLog(const platform::GlApi& api, GLuint shader)
{
    GLint len = 0;
    api.getShaderiv(shader, GL_INFO_LOG_LENGTH, &len);
    if (len <= 1)
    {
        return {};
    }
    std::vector<char> buf(static_cast<std::size_t>(len));
    GLsizei written = 0;
    api.getShaderInfoLog(shader, len, &written, buf.data());
    return std::string(buf.data(), static_cast<std::size_t>(written));
}

std::string programLog(const platform::GlApi& api, GLuint program)
{
    GLint len = 0;
    api.getProgramiv(program, GL_INFO_LOG_LENGTH, &len);
    if (len <= 1)
    {
        return {};
    }
    std::vector<char> buf(static_cast<std::size_t>(len));
    GLsizei written = 0;
    api.getProgramInfoLog(program, len, &written, buf.data());
    return std::string(buf.data(), static_cast<std::size_t>(written));
}

bool isPowerOfTwo(std::uint32_t value)
{
    return value > 0 && (value & (value - 1u)) == 0;
}

/* Builds a texel-snapped orthographic light-space matrix for one CSM cascade
 * to eliminate shadow-edge shimmering during high-speed camera motion. */
Mat4 buildCascadeLightSpace(
    const Vec3& camPos,
    const Vec3& camForward,
    const Vec3& sunDir,
    std::size_t cascadeIndex)
{
    const float radius = CSM_ORTHO_RADIUS[cascadeIndex];
    const float offset = CSM_FORWARD_OFFSET[cascadeIndex];
    const float lightDist = CSM_LIGHT_DISTANCE[cascadeIndex];
    const float farZ = CSM_LIGHT_FAR[cascadeIndex];

    const Vec3 rawCenter = camPos + camForward * offset;
    const Vec3 worldUp = std::fabs(sunDir.y) > 0.98F ? Vec3{0.0F, 0.0F, 1.0F} : Vec3{0.0F, 1.0F, 0.0F};
    const Vec3 lightForward = normalize(sunDir * -1.0F);
    const Vec3 lightRight = normalize(cross(lightForward, worldUp));
    const Vec3 lightUp = cross(lightRight, lightForward);

    const float texelWorldSize = (2.0F * radius) / static_cast<float>(PbrRenderer::SHADOW_MAP_SIZE);
    const float snappedU = std::floor(dot(rawCenter, lightRight) / texelWorldSize) * texelWorldSize;
    const float snappedV = std::floor(dot(rawCenter, lightUp) / texelWorldSize) * texelWorldSize;
    const float depthW = dot(rawCenter, lightForward);
    const Vec3 snappedCenter = lightRight * snappedU + lightUp * snappedV + lightForward * depthW;

    const Mat4 lightProj = Mat4::ortho(-radius, radius, -radius, radius, 1.0F, farZ);
    const Mat4 lightView = Mat4::lookAt(snappedCenter + sunDir * lightDist, snappedCenter, worldUp);
    return lightProj * lightView;
}

MeshAsset resolveCarMeshForIndex(std::int32_t carIndex, const std::string& carKey)
{
    const std::string stem = nfs2CarStemForIndex(carIndex);
    std::error_code ec;

    /* 1. High-poly custom glTF overrides (by car_<idx> or authentic stem). */
    for (const std::string& id : {carKey, stem})
    {
        if (id.empty())
        {
            continue;
        }
        const std::filesystem::path glb = nfs::win32::resolvePath(std::filesystem::path("assets") / "cars" / (id + ".glb"));
        if (std::filesystem::is_regular_file(glb, ec))
        {
            std::string error;
            if (auto loaded = loadGltfFile(glb, error))
            {
                return std::move(*loaded);
            }
        }
    }

    /* 2. Authentic NFS II SE PC .geo + companion .qfs texture archive. */
    for (const std::string& id : {stem, carKey})
    {
        if (id.empty())
        {
            continue;
        }
        for (const std::filesystem::path& rawPath : {
                 std::filesystem::path("gamedata") / "carmodel" / "pc" / (id + ".geo"),
                 std::filesystem::path("gamedata") / "carmodel" / (id + ".geo"),
             })
        {
            const std::filesystem::path resolved = nfs::win32::resolvePath(rawPath);
            if (std::filesystem::is_regular_file(resolved, ec))
            {
                std::string error;
                if (auto loaded = loadGeoCarFile(resolved, error))
                {
                    return std::move(*loaded);
                }
            }
        }
    }

    return buildFallbackSportsCarMesh(carKey);
}

MeshAsset resolveTrackMeshForIndex(std::int32_t trackIndex, const std::string& trackKey)
{
    const std::string stem = nfs2TrackStemForIndex(trackIndex);
    std::error_code ec;

    /* 1. Custom glTF track override. */
    for (const std::string& id : {trackKey, stem})
    {
        if (id.empty())
        {
            continue;
        }
        const std::filesystem::path glb = nfs::win32::resolvePath(std::filesystem::path("assets") / "tracks" / (id + ".glb"));
        if (std::filesystem::is_regular_file(glb, ec))
        {
            std::string error;
            if (auto loaded = loadGltfFile(glb, error))
            {
                return std::move(*loaded);
            }
        }
    }

    /* 2. Authentic NFS II SE TRAC (.trk) + COLL (.col) + QFS/FSH track data. */
    for (const std::string& id : {stem, trackKey})
    {
        if (id.empty())
        {
            continue;
        }
        for (const std::filesystem::path& rawPath : {
                 std::filesystem::path("gamedata") / "tracks" / "se" / (id + ".trk"),
                 std::filesystem::path("gamedata") / "tracks" / "pc" / (id + ".trk"),
                 std::filesystem::path("gamedata") / "tracks" / (id + ".trk"),
             })
        {
            const std::filesystem::path resolved = nfs::win32::resolvePath(rawPath);
            if (std::filesystem::is_regular_file(resolved, ec))
            {
                std::string error;
                if (auto loaded = loadTrkFile(resolved, error))
                {
                    return std::move(*loaded);
                }
            }
        }
    }

    return buildFallbackTrackMesh(trackKey);
}

}

Vec4 carPaintColorForIndex(std::int32_t colorIndex)
{
    static constexpr std::array<Vec4, 8> PALETTE = {{
        {0.82F, 0.09F, 0.09F, 1.0F}, /* Rosso Corsa Red */
        {0.78F, 0.80F, 0.84F, 1.0F}, /* McLaren Silver */
        {0.08F, 0.18F, 0.56F, 1.0F}, /* Midnight Blue */
        {0.94F, 0.76F, 0.08F, 1.0F}, /* Racing Yellow */
        {0.06F, 0.34F, 0.16F, 1.0F}, /* British Racing Green */
        {0.92F, 0.92F, 0.90F, 1.0F}, /* Pearl White */
        {0.09F, 0.09F, 0.11F, 1.0F}, /* Obsidian Black */
        {0.92F, 0.38F, 0.06F, 1.0F}, /* Papaya Orange */
    }};
    const std::size_t idx = colorIndex >= 0 ? static_cast<std::size_t>(colorIndex) % PALETTE.size() : 0u;
    return PALETTE[idx];
}

std::string nfs2CarStemForIndex(std::int32_t carIndex)
{
    /* Authentic NFS II SE car stem table (matches off_414C48 in NFS2SE binary). */
    static constexpr std::array<const char*, 15> STEMS = {
        "mcf1", /* 0: McLaren F1 */
        "ff50", /* 1: Ferrari F50 */
        "f355", /* 2: Ferrari 355 F1 */
        "fgt9", /* 3: Ford GT90 */
        "find", /* 4: Ford Indigo */
        "fmus", /* 5: Ford Mustang Mach III */
        "jagr", /* 6: Jaguar XJ220 */
        "lgt1", /* 7: Lotus GT1 */
        "lesp", /* 8: Lotus Esprit V8 */
        "nazc", /* 9: Italdesign Nazca C2 */
        "cala", /* 10: Italdesign Cala */
        "isde", /* 11: Isdera Commendatore 112i */
        "bbfs", /* 12: Bomber BFS */
        "dayt", /* 13: Tombstone */
        "fzr2", /* 14: FZR 2000 */
    };
    if (carIndex < 0 || static_cast<std::size_t>(carIndex) >= STEMS.size())
    {
        return {};
    }
    return STEMS[static_cast<std::size_t>(carIndex)];
}

std::string nfs2TrackStemForIndex(std::int32_t trackIndex)
{
    const std::int32_t clamped = std::clamp(trackIndex, 0, 99);
    char buf[16]{};
    std::snprintf(buf, sizeof(buf), "tr%02d", clamped);
    return buf;
}

Mat4 buildWheelLocalMatrix(const Vec3& pivot, float steeringRadians, float spinRadians, bool isFrontWheel)
{
    const Mat4 toPivot = Mat4::translation(pivot);
    const Mat4 fromPivot = Mat4::translation({-pivot.x, -pivot.y, -pivot.z});
    const Mat4 spin = Mat4::rotationX(spinRadians);
    if (isFrontWheel && std::fabs(steeringRadians) > 1e-4F)
    {
        return toPivot * Mat4::rotationY(steeringRadians) * spin * fromPivot;
    }
    return toPivot * spin * fromPivot;
}

bool PbrRenderer::compileShader(GLenum type, const std::string& source, GLuint& shader, std::string& error)
{
    shader = m_api->createShader(type);
    if (shader == 0)
    {
        error = "glCreateShader failed for PBR shader";
        return false;
    }

    const GLchar* code = source.c_str();
    m_api->shaderSource(shader, 1, &code, nullptr);
    m_api->compileShader(shader);

    GLint status = GL_FALSE;
    m_api->getShaderiv(shader, GL_COMPILE_STATUS, &status);
    if (status == GL_FALSE)
    {
        error = "PBR shader compile failed: " + shaderLog(*m_api, shader);
        m_api->deleteShader(shader);
        shader = 0;
        return false;
    }
    return true;
}

bool PbrRenderer::linkProgram(GLuint vertexShader, GLuint fragmentShader, GLuint& program, const char* name, std::string& error)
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
        error = std::string("PBR program link failed (") + name + "): " + programLog(*m_api, program);
        m_api->deleteProgram(program);
        program = 0;
        return false;
    }
    return true;
}

bool PbrRenderer::createShadowMaps()
{
    m_hasShadows = false;
    for (std::size_t i = 0; i < CSM_NUM_CASCADES; ++i)
    {
        m_api->genFramebuffers(1, &m_shadowFbo[i]);
        m_api->bindFramebuffer(GL_FRAMEBUFFER, m_shadowFbo[i]);

        m_api->genTextures(1, &m_shadowDepthTex[i]);
        m_api->activeTexture(GL_TEXTURE0);
        m_api->bindTexture(GL_TEXTURE_2D, m_shadowDepthTex[i]);
        m_api->texImage2D(GL_TEXTURE_2D, 0, GL_RGBA, SHADOW_MAP_SIZE, SHADOW_MAP_SIZE, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        m_api->texParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        m_api->texParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        m_api->texParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        m_api->texParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        m_api->framebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_shadowDepthTex[i], 0);

        m_api->genRenderbuffers(1, &m_shadowDepthRbo[i]);
        m_api->bindRenderbuffer(GL_RENDERBUFFER, m_shadowDepthRbo[i]);
        if (m_kind == platform::GlApiKind::Es)
        {
            m_api->renderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT16, SHADOW_MAP_SIZE, SHADOW_MAP_SIZE);
        }
        else
        {
            m_api->renderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, SHADOW_MAP_SIZE, SHADOW_MAP_SIZE);
        }
        m_api->framebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, m_shadowDepthRbo[i]);
        m_api->bindRenderbuffer(GL_RENDERBUFFER, 0);

        const bool complete = m_api->checkFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
        m_api->bindTexture(GL_TEXTURE_2D, 0);
        m_api->bindFramebuffer(GL_FRAMEBUFFER, 0);
        if (!complete)
        {
            destroyShadowMaps();
            return false;
        }
    }

    m_hasShadows = true;
    return true;
}

void PbrRenderer::destroyShadowMaps()
{
    m_hasShadows = false;
    if (m_api == nullptr)
    {
        return;
    }
    for (std::size_t i = 0; i < CSM_NUM_CASCADES; ++i)
    {
        if (m_shadowDepthRbo[i] != 0)
        {
            m_api->deleteRenderbuffers(1, &m_shadowDepthRbo[i]);
            m_shadowDepthRbo[i] = 0;
        }
        if (m_shadowDepthTex[i] != 0)
        {
            m_api->deleteTextures(1, &m_shadowDepthTex[i]);
            m_shadowDepthTex[i] = 0;
        }
        if (m_shadowFbo[i] != 0)
        {
            m_api->deleteFramebuffers(1, &m_shadowFbo[i]);
            m_shadowFbo[i] = 0;
        }
    }
}

void PbrRenderer::destroyGpuMesh(GpuMeshAsset& mesh)
{
    if (m_api == nullptr)
    {
        return;
    }
    for (GpuSubMesh& sub : mesh.subMeshes)
    {
        if (sub.albedoTexture != 0 && m_api->deleteTextures != nullptr)
        {
            m_api->deleteTextures(1, &sub.albedoTexture);
            sub.albedoTexture = 0;
        }
        if (sub.vbo != 0 && m_api->deleteBuffers != nullptr)
        {
            m_api->deleteBuffers(1, &sub.vbo);
            sub.vbo = 0;
        }
        if (sub.ibo != 0 && m_api->deleteBuffers != nullptr)
        {
            m_api->deleteBuffers(1, &sub.ibo);
            sub.ibo = 0;
        }
    }
}

void PbrRenderer::destroyMeshes()
{
    if (m_api != nullptr)
    {
        for (auto& [id, mesh] : m_gpuMeshes)
        {
            destroyGpuMesh(mesh);
        }
    }
    m_gpuMeshes.clear();
}

GLuint PbrRenderer::uploadAlbedoTexture(const RgbaTextureData& texture, MaterialTag tag)
{
    if (m_api == nullptr || !texture.valid())
    {
        return 0;
    }

    GLuint texId = 0;
    m_api->genTextures(1, &texId);
    if (texId == 0)
    {
        return 0;
    }

    m_api->activeTexture(GL_TEXTURE0);
    m_api->bindTexture(GL_TEXTURE_2D, texId);
    if (m_api->pixelStorei != nullptr)
    {
        m_api->pixelStorei(GL_UNPACK_ALIGNMENT, 1);
    }

    m_api->texImage2D(
        GL_TEXTURE_2D,
        0,
        GL_RGBA,
        static_cast<GLsizei>(texture.width),
        static_cast<GLsizei>(texture.height),
        0,
        GL_RGBA,
        GL_UNSIGNED_BYTE,
        texture.rgba.data());

    const bool pot = isPowerOfTwo(texture.width) && isPowerOfTwo(texture.height);
    const bool tileWrap = (tag == MaterialTag::Asphalt || tag == MaterialTag::Terrain || tag == MaterialTag::Building) &&
                          (pot || m_kind == platform::GlApiKind::Desktop || m_api->majorVersion >= 3);
    const GLint wrapMode = tileWrap ? GL_REPEAT : GL_CLAMP_TO_EDGE;
    m_api->texParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrapMode);
    m_api->texParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrapMode);
    m_api->texParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

    const bool canMipmap = m_api->hasMipmapGeneration && m_api->generateMipmap != nullptr &&
                           (pot || m_kind == platform::GlApiKind::Desktop || m_api->majorVersion >= 3);
    if (canMipmap)
    {
        m_api->texParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        m_api->generateMipmap(GL_TEXTURE_2D);
        if (m_api->hasAnisotropy && m_api->texParameterf != nullptr && m_api->maxAnisotropy > 1.0F)
        {
            m_api->texParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, std::min(m_api->maxAnisotropy, 8.0F));
        }
    }
    else
    {
        m_api->texParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    }

    m_api->bindTexture(GL_TEXTURE_2D, 0);
    return texId;
}

bool PbrRenderer::initialize(const platform::GlApi& api, platform::GlApiKind kind, std::string& error)
{
    shutdown();
    m_api = &api;
    m_kind = kind;

    if (m_api->genBuffers == nullptr || m_api->bindBuffer == nullptr ||
        m_api->bufferData == nullptr || m_api->drawElements == nullptr ||
        m_api->uniform4f == nullptr)
    {
        error = "PBR renderer requires VBO/IBO and uniform4f OpenGL entry points";
        return false;
    }

    const std::string preamble = shaderPreamble(kind);
    if (!compileShader(GL_VERTEX_SHADER, preamble + PBR_VS_BODY, m_pbrVs, error) ||
        !compileShader(GL_FRAGMENT_SHADER, preamble + PBR_FS_BODY, m_pbrFs, error) ||
        !linkProgram(m_pbrVs, m_pbrFs, m_pbrProgram, "pbr", error))
    {
        shutdown();
        return false;
    }

    if (!compileShader(GL_VERTEX_SHADER, preamble + SHADOW_VS_BODY, m_shadowVs, error) ||
        !compileShader(GL_FRAGMENT_SHADER, preamble + SHADOW_FS_BODY, m_shadowFs, error) ||
        !linkProgram(m_shadowVs, m_shadowFs, m_shadowProgram, "shadow", error))
    {
        shutdown();
        return false;
    }

    if (!compileShader(GL_VERTEX_SHADER, preamble + SKY_VS_BODY, m_skyVs, error) ||
        !compileShader(GL_FRAGMENT_SHADER, preamble + SKY_FS_BODY, m_skyFs, error) ||
        !linkProgram(m_skyVs, m_skyFs, m_skyProgram, "sky", error))
    {
        shutdown();
        return false;
    }

    m_pbrAttrPos = m_api->getAttribLocation(m_pbrProgram, "aPosition");
    m_pbrAttrNormal = m_api->getAttribLocation(m_pbrProgram, "aNormal");
    m_pbrAttrUv = m_api->getAttribLocation(m_pbrProgram, "aTexCoord");
    m_pbrAttrColor = m_api->getAttribLocation(m_pbrProgram, "aColor");
    m_pbrUniModel = m_api->getUniformLocation(m_pbrProgram, "uModel");
    m_pbrUniViewProj = m_api->getUniformLocation(m_pbrProgram, "uViewProj");
    m_pbrUniLightSpace[0] = m_api->getUniformLocation(m_pbrProgram, "uLightSpace0");
    m_pbrUniLightSpace[1] = m_api->getUniformLocation(m_pbrProgram, "uLightSpace1");
    m_pbrUniLightSpace[2] = m_api->getUniformLocation(m_pbrProgram, "uLightSpace2");
    m_pbrUniCascadeSplits = m_api->getUniformLocation(m_pbrProgram, "uCascadeSplits");
    m_pbrUniCameraPos = m_api->getUniformLocation(m_pbrProgram, "uCameraPos");
    m_pbrUniSunDir = m_api->getUniformLocation(m_pbrProgram, "uSunDir");
    m_pbrUniSunColor = m_api->getUniformLocation(m_pbrProgram, "uSunColor");
    m_pbrUniSkyTop = m_api->getUniformLocation(m_pbrProgram, "uSkyTop");
    m_pbrUniSkyHorizon = m_api->getUniformLocation(m_pbrProgram, "uSkyHorizon");
    m_pbrUniBaseColor = m_api->getUniformLocation(m_pbrProgram, "uBaseColor");
    m_pbrUniSecondaryColor = m_api->getUniformLocation(m_pbrProgram, "uSecondaryColor");
    m_pbrUniMaterialParams = m_api->getUniformLocation(m_pbrProgram, "uMaterialParams");
    m_pbrUniMaterialTag = m_api->getUniformLocation(m_pbrProgram, "uMaterialTag");
    m_pbrUniEmissive = m_api->getUniformLocation(m_pbrProgram, "uEmissive");
    m_pbrUniFogColor = m_api->getUniformLocation(m_pbrProgram, "uFogColor");
    m_pbrUniFogParams = m_api->getUniformLocation(m_pbrProgram, "uFogParams");
    m_pbrUniHeadlightPosL = m_api->getUniformLocation(m_pbrProgram, "uHeadlightPosL");
    m_pbrUniHeadlightPosR = m_api->getUniformLocation(m_pbrProgram, "uHeadlightPosR");
    m_pbrUniHeadlightDir = m_api->getUniformLocation(m_pbrProgram, "uHeadlightDir");
    m_pbrUniHeadlightIntensity = m_api->getUniformLocation(m_pbrProgram, "uHeadlightIntensity");
    m_pbrUniAlbedoMap = m_api->getUniformLocation(m_pbrProgram, "uAlbedoMap");
    m_pbrUniTextureParams = m_api->getUniformLocation(m_pbrProgram, "uTextureParams");
    m_pbrUniShadowMaps[0] = m_api->getUniformLocation(m_pbrProgram, "uShadowMap0");
    m_pbrUniShadowMaps[1] = m_api->getUniformLocation(m_pbrProgram, "uShadowMap1");
    m_pbrUniShadowMaps[2] = m_api->getUniformLocation(m_pbrProgram, "uShadowMap2");
    m_pbrUniHasShadowMap = m_api->getUniformLocation(m_pbrProgram, "uHasShadowMap");

    m_shadowAttrPos = m_api->getAttribLocation(m_shadowProgram, "aPosition");
    m_shadowUniLightMvp = m_api->getUniformLocation(m_shadowProgram, "uLightMvp");

    m_skyAttrPos = m_api->getAttribLocation(m_skyProgram, "aPosition");
    m_skyUniTop = m_api->getUniformLocation(m_skyProgram, "uSkyTop");
    m_skyUniHorizon = m_api->getUniformLocation(m_skyProgram, "uSkyHorizon");
    m_skyUniSunDir = m_api->getUniformLocation(m_skyProgram, "uSunDir");
    m_skyUniCamRight = m_api->getUniformLocation(m_skyProgram, "uCamRight");
    m_skyUniCamUp = m_api->getUniformLocation(m_skyProgram, "uCamUp");
    m_skyUniCamForward = m_api->getUniformLocation(m_skyProgram, "uCamForward");
    m_skyUniSkyParams = m_api->getUniformLocation(m_skyProgram, "uSkyParams");
    m_skyUniNightFactor = m_api->getUniformLocation(m_skyProgram, "uNightFactor");

    createShadowMaps();
    m_initialized = true;
    return true;
}

void PbrRenderer::shutdown()
{
    if (m_api != nullptr)
    {
        destroyMeshes();
        destroyShadowMaps();

        auto delProg = [&](GLuint& p) {
            if (p != 0)
            {
                m_api->deleteProgram(p);
                p = 0;
            }
        };
        auto delShader = [&](GLuint& s) {
            if (s != 0)
            {
                m_api->deleteShader(s);
                s = 0;
            }
        };

        delProg(m_pbrProgram);
        delProg(m_shadowProgram);
        delProg(m_skyProgram);
        delShader(m_pbrVs);
        delShader(m_pbrFs);
        delShader(m_shadowVs);
        delShader(m_shadowFs);
        delShader(m_skyVs);
        delShader(m_skyFs);
    }

    m_initialized = false;
    m_api = nullptr;
}

bool PbrRenderer::ready() const
{
    return m_initialized;
}

bool PbrRenderer::registerMeshAsset(const std::string& key, const MeshAsset& cpuAsset)
{
    if (!m_initialized || key.empty())
    {
        return false;
    }
    if (const auto existing = m_gpuMeshes.find(key); existing != m_gpuMeshes.end())
    {
        destroyGpuMesh(existing->second);
        m_gpuMeshes.erase(existing);
    }
    return getOrUploadAsset(key, cpuAsset) != nullptr;
}

const PbrRenderer::GpuMeshAsset* PbrRenderer::getOrUploadAsset(const std::string& key, const MeshAsset& cpuAsset)
{
    if (const auto found = m_gpuMeshes.find(key); found != m_gpuMeshes.end())
    {
        return &found->second;
    }

    GpuMeshAsset gpu;
    gpu.subMeshes.reserve(cpuAsset.subMeshes.size());

    for (const SubMesh& sub : cpuAsset.subMeshes)
    {
        if (sub.vertices.empty() || sub.indices.empty())
        {
            continue;
        }
        GpuSubMesh g;
        g.material = sub.material;
        g.isWheel = sub.isWheel;
        g.isFrontWheel = sub.isFrontWheel;
        g.pivot = sub.pivot;
        g.indexCount = static_cast<std::uint32_t>(sub.indices.size());

        if (sub.material.albedoTexture.valid())
        {
            g.albedoTexture = uploadAlbedoTexture(sub.material.albedoTexture, sub.material.tag);
        }
        /* Free duplicated CPU pixel buffer once uploaded to GPU VRAM. */
        g.material.albedoTexture.rgba.clear();
        g.material.albedoTexture.rgba.shrink_to_fit();

        m_api->genBuffers(1, &g.vbo);
        m_api->bindBuffer(GL_ARRAY_BUFFER, g.vbo);
        m_api->bufferData(
            GL_ARRAY_BUFFER,
            static_cast<GLsizeiptr>(sub.vertices.size() * sizeof(PbrVertex)),
            sub.vertices.data(),
            GL_STATIC_DRAW);

        m_api->genBuffers(1, &g.ibo);
        m_api->bindBuffer(GL_ELEMENT_ARRAY_BUFFER, g.ibo);
        m_api->bufferData(
            GL_ELEMENT_ARRAY_BUFFER,
            static_cast<GLsizeiptr>(sub.indices.size() * sizeof(std::uint32_t)),
            sub.indices.data(),
            GL_STATIC_DRAW);

        gpu.subMeshes.push_back(std::move(g));
    }

    m_api->bindBuffer(GL_ARRAY_BUFFER, 0);
    m_api->bindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);

    auto [it, inserted] = m_gpuMeshes.emplace(key, std::move(gpu));
    (void)inserted;
    return &it->second;
}

void PbrRenderer::renderSky(
    const EnvironmentState& env,
    const Vec3& camRight,
    const Vec3& camUp,
    const Vec3& camForward,
    float aspect,
    float fovRad,
    float timeSeconds)
{
    m_api->disable(GL_DEPTH_TEST);
    m_api->disable(GL_BLEND);
    m_api->depthMask(GL_FALSE);
    m_api->useProgram(m_skyProgram);

    const Vec3 top = env.nightMode ? Vec3{0.015F, 0.025F, 0.075F} : env.skyTopColor;
    const Vec3 horizon = env.nightMode ? Vec3{0.055F, 0.075F, 0.135F} : env.skyHorizonColor;
    const Vec3 sunDir = normalize(env.sunDirection);
    const float tanHalfFov = std::tan(fovRad * 0.5F);
    const float weatherFactor = env.rainEnabled ? 0.85F : (env.fogEnabled ? 0.35F : 0.05F);

    if (m_skyUniTop >= 0) m_api->uniform3f(m_skyUniTop, top.x, top.y, top.z);
    if (m_skyUniHorizon >= 0) m_api->uniform3f(m_skyUniHorizon, horizon.x, horizon.y, horizon.z);
    if (m_skyUniSunDir >= 0) m_api->uniform3f(m_skyUniSunDir, sunDir.x, sunDir.y, sunDir.z);
    if (m_skyUniCamRight >= 0) m_api->uniform3f(m_skyUniCamRight, camRight.x, camRight.y, camRight.z);
    if (m_skyUniCamUp >= 0) m_api->uniform3f(m_skyUniCamUp, camUp.x, camUp.y, camUp.z);
    if (m_skyUniCamForward >= 0) m_api->uniform3f(m_skyUniCamForward, camForward.x, camForward.y, camForward.z);
    if (m_skyUniSkyParams >= 0) m_api->uniform4f(m_skyUniSkyParams, aspect, tanHalfFov, timeSeconds, weatherFactor);
    if (m_skyUniNightFactor >= 0) m_api->uniform1f(m_skyUniNightFactor, env.nightMode ? 1.0F : 0.0F);

    if (m_skyAttrPos >= 0)
    {
        m_api->enableVertexAttribArray(static_cast<GLuint>(m_skyAttrPos));
        m_api->vertexAttribPointer(static_cast<GLuint>(m_skyAttrPos), 2, GL_FLOAT, GL_FALSE, 0, SKY_QUAD);
        m_api->drawArrays(GL_TRIANGLE_STRIP, 0, 4);
        m_api->disableVertexAttribArray(static_cast<GLuint>(m_skyAttrPos));
    }
    m_api->depthMask(GL_TRUE);
    m_api->enable(GL_DEPTH_TEST);
}

void PbrRenderer::drawMesh(
    const GpuMeshAsset& mesh,
    const Mat4& modelMatrix,
    const Mat4& shadowLightSpace,
    bool shadowPass,
    const CarDrawParams& params)
{
    const GLsizei stride = static_cast<GLsizei>(sizeof(PbrVertex));
    for (const GpuSubMesh& sub : mesh.subMeshes)
    {
        const Mat4 subModel = sub.isWheel
                                  ? modelMatrix * buildWheelLocalMatrix(sub.pivot, params.steeringRadians, params.wheelSpinRadians, sub.isFrontWheel)
                                  : modelMatrix;

        m_api->bindBuffer(GL_ARRAY_BUFFER, sub.vbo);
        m_api->bindBuffer(GL_ELEMENT_ARRAY_BUFFER, sub.ibo);

        if (shadowPass)
        {
            const Mat4 lightMvp = shadowLightSpace * subModel;
            m_api->uniformMatrix4fv(m_shadowUniLightMvp, 1, GL_FALSE, lightMvp.m.data());
            if (m_shadowAttrPos >= 0)
            {
                m_api->enableVertexAttribArray(static_cast<GLuint>(m_shadowAttrPos));
                m_api->vertexAttribPointer(static_cast<GLuint>(m_shadowAttrPos), 3, GL_FLOAT, GL_FALSE, stride, nullptr);
            }
            m_api->drawElements(GL_TRIANGLES, static_cast<GLsizei>(sub.indexCount), GL_UNSIGNED_INT, nullptr);
            if (m_shadowAttrPos >= 0)
            {
                m_api->disableVertexAttribArray(static_cast<GLuint>(m_shadowAttrPos));
            }
            continue;
        }

        if (sub.material.transparent)
        {
            m_api->enable(GL_BLEND);
            m_api->blendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        }
        else
        {
            m_api->disable(GL_BLEND);
        }

        Vec4 baseColor = sub.material.baseColor;
        if ((sub.material.tag == MaterialTag::CarPaint || sub.material.usesNfs2PaintMask) && params.colorIndex >= 0)
        {
            baseColor = carPaintColorForIndex(params.colorIndex);
        }

        const Vec4 secondaryColor = sub.material.secondaryColor;

        m_api->uniformMatrix4fv(m_pbrUniModel, 1, GL_FALSE, subModel.m.data());
        m_api->uniform4f(m_pbrUniBaseColor, baseColor.x, baseColor.y, baseColor.z, baseColor.w);
        if (m_pbrUniSecondaryColor >= 0)
        {
            m_api->uniform4f(m_pbrUniSecondaryColor, secondaryColor.x, secondaryColor.y, secondaryColor.z, secondaryColor.w);
        }
        m_api->uniform4f(
            m_pbrUniMaterialParams,
            sub.material.metallic,
            sub.material.roughness,
            sub.material.clearcoat,
            sub.material.clearcoatRoughness);
        m_api->uniform1f(m_pbrUniMaterialTag, static_cast<float>(sub.material.tag));

        const bool hasAlbedo = sub.albedoTexture != 0;
        if (m_pbrUniTextureParams >= 0)
        {
            m_api->uniform4f(
                m_pbrUniTextureParams,
                hasAlbedo ? 1.0F : 0.0F,
                (hasAlbedo && sub.material.usesNfs2PaintMask) ? 1.0F : 0.0F,
                0.0F,
                0.0F);
        }
        if (hasAlbedo)
        {
            m_api->activeTexture(GL_TEXTURE0);
            m_api->bindTexture(GL_TEXTURE_2D, sub.albedoTexture);
            if (m_pbrUniAlbedoMap >= 0)
            {
                m_api->uniform1i(m_pbrUniAlbedoMap, 0);
            }
        }

        Vec3 emissive = sub.material.emissive;
        if (sub.material.tag == MaterialTag::Headlight && !params.headlightsOn)
        {
            emissive = {0.35F, 0.35F, 0.30F};
        }
        else if (sub.material.tag == MaterialTag::Taillight && params.braking)
        {
            emissive = {4.5F, 0.15F, 0.10F};
        }
        m_api->uniform3f(m_pbrUniEmissive, emissive.x, emissive.y, emissive.z);

        const auto* zero = static_cast<const std::uint8_t*>(nullptr);
        if (m_pbrAttrPos >= 0)
        {
            m_api->enableVertexAttribArray(static_cast<GLuint>(m_pbrAttrPos));
            m_api->vertexAttribPointer(static_cast<GLuint>(m_pbrAttrPos), 3, GL_FLOAT, GL_FALSE, stride, zero + offsetof(PbrVertex, position));
        }
        if (m_pbrAttrNormal >= 0)
        {
            m_api->enableVertexAttribArray(static_cast<GLuint>(m_pbrAttrNormal));
            m_api->vertexAttribPointer(static_cast<GLuint>(m_pbrAttrNormal), 3, GL_FLOAT, GL_FALSE, stride, zero + offsetof(PbrVertex, normal));
        }
        if (m_pbrAttrUv >= 0)
        {
            m_api->enableVertexAttribArray(static_cast<GLuint>(m_pbrAttrUv));
            m_api->vertexAttribPointer(static_cast<GLuint>(m_pbrAttrUv), 2, GL_FLOAT, GL_FALSE, stride, zero + offsetof(PbrVertex, uv));
        }
        if (m_pbrAttrColor >= 0)
        {
            m_api->enableVertexAttribArray(static_cast<GLuint>(m_pbrAttrColor));
            m_api->vertexAttribPointer(static_cast<GLuint>(m_pbrAttrColor), 4, GL_FLOAT, GL_FALSE, stride, zero + offsetof(PbrVertex, color));
        }

        m_api->drawElements(GL_TRIANGLES, static_cast<GLsizei>(sub.indexCount), GL_UNSIGNED_INT, nullptr);

        if (m_pbrAttrPos >= 0) m_api->disableVertexAttribArray(static_cast<GLuint>(m_pbrAttrPos));
        if (m_pbrAttrNormal >= 0) m_api->disableVertexAttribArray(static_cast<GLuint>(m_pbrAttrNormal));
        if (m_pbrAttrUv >= 0) m_api->disableVertexAttribArray(static_cast<GLuint>(m_pbrAttrUv));
        if (m_pbrAttrColor >= 0) m_api->disableVertexAttribArray(static_cast<GLuint>(m_pbrAttrColor));

        if (hasAlbedo)
        {
            m_api->activeTexture(GL_TEXTURE0);
            m_api->bindTexture(GL_TEXTURE_2D, 0);
        }
    }

    m_api->bindBuffer(GL_ARRAY_BUFFER, 0);
    m_api->bindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
}

void PbrRenderer::renderScene(const SceneFrame& frame, GLuint targetFramebuffer, std::int32_t targetWidth, std::int32_t targetHeight)
{
    if (!m_initialized || targetWidth <= 0 || targetHeight <= 0)
    {
        return;
    }

    const float aspect = static_cast<float>(targetWidth) / static_cast<float>(targetHeight);
    const float fovRad = frame.camera.fovYDegrees * (std::numbers::pi_v<float> / 180.0F);
    const Mat4 proj = Mat4::perspective(fovRad, aspect, frame.camera.nearPlane, frame.camera.farPlane);

    const Vec3 forward = normalize(frame.camera.orientationValid ? frame.camera.orientation.forward() : Vec3{0.0F, 0.0F, 1.0F});
    const Vec3 rawUp = frame.camera.orientationValid ? frame.camera.orientation.up() : Vec3{0.0F, 1.0F, 0.0F};
    const Vec3 camRight = normalize(cross(forward, rawUp));
    const Vec3 camUp = cross(camRight, forward);
    const Mat4 view = Mat4::lookAt(frame.camera.position, frame.camera.position + forward, camUp);
    const Mat4 viewProj = proj * view;

    const Vec3 sunDir = normalize(frame.environment.sunDirection);
    std::array<Mat4, CSM_NUM_CASCADES> cascadeLightSpaces{};
    for (std::size_t c = 0; c < CSM_NUM_CASCADES; ++c)
    {
        cascadeLightSpaces[c] = buildCascadeLightSpace(frame.camera.position, forward, sunDir, c);
    }

    /* Lazily cache track and car GPU assets (glTF override -> authentic NFS II SE GEO/TRK/QFS -> fallback). */
    const std::string trackKey = "track_" + std::to_string(frame.environment.trackIndex);
    const GpuMeshAsset* trackMesh = nullptr;
    if (const auto it = m_gpuMeshes.find(trackKey); it != m_gpuMeshes.end())
    {
        trackMesh = &it->second;
    }
    else
    {
        const MeshAsset cpuTrack = resolveTrackMeshForIndex(frame.environment.trackIndex, trackKey);
        trackMesh = getOrUploadAsset(trackKey, cpuTrack);
    }

    std::vector<const GpuMeshAsset*> carMeshes;
    carMeshes.reserve(frame.cars.size());
    for (const CarInstance& car : frame.cars)
    {
        const std::int32_t safeCarIdx = std::max(0, car.carIndex);
        const std::string carKey = "car_" + std::to_string(safeCarIdx);
        const GpuMeshAsset* carMesh = nullptr;
        if (const auto it = m_gpuMeshes.find(carKey); it != m_gpuMeshes.end())
        {
            carMesh = &it->second;
        }
        else
        {
            const MeshAsset cpuCar = resolveCarMeshForIndex(safeCarIdx, carKey);
            carMesh = getOrUploadAsset(carKey, cpuCar);
        }
        carMeshes.push_back(carMesh);
    }

    /* Pass 1: 3-Cascade Directional Shadow Map Pass (near / mid / far). */
    if (m_hasShadows)
    {
        m_api->viewport(0, 0, SHADOW_MAP_SIZE, SHADOW_MAP_SIZE);
        m_api->scissor(0, 0, SHADOW_MAP_SIZE, SHADOW_MAP_SIZE);
        m_api->enable(GL_DEPTH_TEST);
        m_api->depthMask(GL_TRUE);
        m_api->disable(GL_BLEND);
        m_api->clearColor(1.0F, 1.0F, 1.0F, 1.0F);
        m_api->useProgram(m_shadowProgram);

        const CarDrawParams trackParams{};
        for (std::size_t c = 0; c < CSM_NUM_CASCADES; ++c)
        {
            m_api->bindFramebuffer(GL_FRAMEBUFFER, m_shadowFbo[c]);
            m_api->clear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

            if (trackMesh != nullptr)
            {
                drawMesh(*trackMesh, Mat4::identity(), cascadeLightSpaces[c], true, trackParams);
            }
            for (std::size_t i = 0; i < frame.cars.size(); ++i)
            {
                if (carMeshes[i] != nullptr)
                {
                    const CarInstance& car = frame.cars[i];
                    const Mat4 model = Mat4::fromBasisAndPosition(car.orientation, car.position);
                    CarDrawParams params;
                    params.steeringRadians = car.steeringRadians;
                    params.wheelSpinRadians = car.wheelSpinRadians;
                    drawMesh(*carMeshes[i], model, cascadeLightSpaces[c], true, params);
                }
            }
        }
    }

    /* Pass 2: Main 3D PBR Scene into targetFramebuffer. */
    m_api->bindFramebuffer(GL_FRAMEBUFFER, targetFramebuffer);
    m_api->viewport(0, 0, targetWidth, targetHeight);
    m_api->scissor(0, 0, targetWidth, targetHeight);
    m_api->depthMask(GL_TRUE);
    m_api->clear(GL_DEPTH_BUFFER_BIT);

    const float timeSeconds = static_cast<float>(frame.frameIndex % 864000u) / 60.0F;
    renderSky(frame.environment, camRight, camUp, forward, aspect, fovRad, timeSeconds);

    m_api->useProgram(m_pbrProgram);
    m_api->uniformMatrix4fv(m_pbrUniViewProj, 1, GL_FALSE, viewProj.m.data());
    for (std::size_t c = 0; c < CSM_NUM_CASCADES; ++c)
    {
        if (m_pbrUniLightSpace[c] >= 0)
        {
            m_api->uniformMatrix4fv(m_pbrUniLightSpace[c], 1, GL_FALSE, cascadeLightSpaces[c].m.data());
        }
    }
    if (m_pbrUniCascadeSplits >= 0)
    {
        m_api->uniform3f(m_pbrUniCascadeSplits, CSM_SPLIT_DISTANCES[0], CSM_SPLIT_DISTANCES[1], CSM_SPLIT_DISTANCES[2]);
    }
    m_api->uniform3f(m_pbrUniCameraPos, frame.camera.position.x, frame.camera.position.y, frame.camera.position.z);
    m_api->uniform3f(m_pbrUniSunDir, sunDir.x, sunDir.y, sunDir.z);
    m_api->uniform3f(m_pbrUniSunColor, frame.environment.sunColor.x, frame.environment.sunColor.y, frame.environment.sunColor.z);

    const Vec3 skyTop = frame.environment.nightMode ? Vec3{0.015F, 0.025F, 0.075F} : frame.environment.skyTopColor;
    const Vec3 skyHorizon = frame.environment.nightMode ? Vec3{0.055F, 0.075F, 0.135F} : frame.environment.skyHorizonColor;
    m_api->uniform3f(m_pbrUniSkyTop, skyTop.x, skyTop.y, skyTop.z);
    m_api->uniform3f(m_pbrUniSkyHorizon, skyHorizon.x, skyHorizon.y, skyHorizon.z);
    m_api->uniform3f(m_pbrUniFogColor, frame.environment.fogColor.x, frame.environment.fogColor.y, frame.environment.fogColor.z);
    m_api->uniform4f(
        m_pbrUniFogParams,
        frame.environment.fogEnabled ? 1.0F : 0.0F,
        frame.environment.fogDensity,
        frame.environment.rainEnabled ? 1.0F : 0.0F,
        frame.environment.nightMode ? 1.0F : 0.0F);

    /* Dual-cone vehicle headlight spotlights (left + right front emitters). */
    Vec3 hlPosL = frame.camera.position;
    Vec3 hlPosR = frame.camera.position;
    Vec3 hlDir = forward;
    float hlIntensity = 0.0F;
    if (!frame.cars.empty() && (frame.cars[0].headlightsOn || frame.environment.nightMode))
    {
        const CarInstance& hero = frame.cars[0];
        const Vec3 carFwd = normalize(hero.orientation.forward());
        const Vec3 carRight = normalize(hero.orientation.right());
        const Vec3 bumperCenter = hero.position + carFwd * 2.15F + Vec3{0.0F, 0.58F, 0.0F};
        hlPosL = bumperCenter - carRight * 0.72F;
        hlPosR = bumperCenter + carRight * 0.72F;
        hlDir = normalize(carFwd - Vec3{0.0F, 0.07F, 0.0F});
        hlIntensity = frame.environment.nightMode ? 1.15F : 0.75F;
    }
    if (m_pbrUniHeadlightPosL >= 0) m_api->uniform3f(m_pbrUniHeadlightPosL, hlPosL.x, hlPosL.y, hlPosL.z);
    if (m_pbrUniHeadlightPosR >= 0) m_api->uniform3f(m_pbrUniHeadlightPosR, hlPosR.x, hlPosR.y, hlPosR.z);
    if (m_pbrUniHeadlightDir >= 0) m_api->uniform3f(m_pbrUniHeadlightDir, hlDir.x, hlDir.y, hlDir.z);
    if (m_pbrUniHeadlightIntensity >= 0) m_api->uniform1f(m_pbrUniHeadlightIntensity, hlIntensity);

    if (m_hasShadows)
    {
        for (std::size_t c = 0; c < CSM_NUM_CASCADES; ++c)
        {
            const GLenum unit = static_cast<GLenum>(GL_TEXTURE1 + static_cast<GLenum>(c));
            m_api->activeTexture(unit);
            m_api->bindTexture(GL_TEXTURE_2D, m_shadowDepthTex[c]);
            if (m_pbrUniShadowMaps[c] >= 0)
            {
                m_api->uniform1i(m_pbrUniShadowMaps[c], static_cast<GLint>(1 + c));
            }
        }
        m_api->uniform1f(m_pbrUniHasShadowMap, 1.0F);
        m_api->activeTexture(GL_TEXTURE0);
    }
    else
    {
        m_api->uniform1f(m_pbrUniHasShadowMap, 0.0F);
    }

    if (trackMesh != nullptr)
    {
        const CarDrawParams trackParams{};
        drawMesh(*trackMesh, Mat4::identity(), cascadeLightSpaces[0], false, trackParams);
    }

    for (std::size_t i = 0; i < frame.cars.size(); ++i)
    {
        if (carMeshes[i] != nullptr)
        {
            const CarInstance& car = frame.cars[i];
            const Mat4 model = Mat4::fromBasisAndPosition(car.orientation, car.position);
            CarDrawParams params;
            params.colorIndex = car.colorIndex;
            params.steeringRadians = car.steeringRadians;
            params.wheelSpinRadians = car.wheelSpinRadians;
            params.braking = car.braking;
            params.headlightsOn = car.headlightsOn || frame.environment.nightMode;
            drawMesh(*carMeshes[i], model, cascadeLightSpaces[0], false, params);
        }
    }

    if (m_hasShadows)
    {
        for (std::size_t c = 0; c < CSM_NUM_CASCADES; ++c)
        {
            const GLenum unit = static_cast<GLenum>(GL_TEXTURE1 + static_cast<GLenum>(c));
            m_api->activeTexture(unit);
            m_api->bindTexture(GL_TEXTURE_2D, 0);
        }
        m_api->activeTexture(GL_TEXTURE0);
    }
}

}
