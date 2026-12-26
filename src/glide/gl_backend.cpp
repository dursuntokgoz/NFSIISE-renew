#include "glide/gl_backend.hpp"

#include "app/config.hpp"
#include "app/wrapper.hpp"
#include "game/texture_pack.hpp"
#include "platform/window.hpp"
#include "remaster/scene_bridge.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include <SDL3/SDL_video.h>

namespace nfs::glide {

namespace {

constexpr GLenum GL_RGBA16F_ENUM = 0x881A;
constexpr GLenum GL_HALF_FLOAT_ENUM = 0x140B;
constexpr GLenum GL_DEPTH_COMPONENT24_ENUM = 0x81A6;
constexpr GLenum GL_READ_FRAMEBUFFER_ENUM = 0x8CA8;
constexpr GLenum GL_DRAW_FRAMEBUFFER_ENUM = 0x8CA9;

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

const char* GAME_VERTEX_BODY = R"(
ATTR vec3 aPosition;
ATTR vec4 aColor;
ATTR vec3 aTexCoord;
ATTR float aFog;

VARY_OUT vec4 vColor;
VARY_OUT vec3 vTexCoord;
VARY_OUT float vFog;
VARY_OUT vec2 vNdcPos;

uniform mat4 uMatrix;

void main()
{
    vColor = aColor;
    vTexCoord = aTexCoord;
    vFog = aFog;
    vec4 clipPos = uMatrix * vec4(aPosition, 1.0);
    vNdcPos = clipPos.xy;
    gl_Position = clipPos;
}
)";

const char* GAME_FRAGMENT_BODY = R"(
VARY_IN vec4 vColor;
VARY_IN vec3 vTexCoord;
VARY_IN float vFog;
VARY_IN vec2 vNdcPos;

uniform sampler2D uTextureSampler;
uniform float uTextureEnabled;
uniform float uFogEnabled;
uniform vec3 uFogColor;
uniform float uEnhancedLighting;

void main()
{
    vec2 uv = vTexCoord.st / max(vTexCoord.z, 0.000001);
    vec4 texel = uTextureEnabled * TEX2D(uTextureSampler, uv);
    vec4 result = vColor * ((1.0 - uTextureEnabled) + texel);

    if (result.a <= 16.0 / 255.0)
    {
        discard;
    }

#if NFS_MODERN_GL
    /* Next-Gen Per-Pixel 3D Normal, Micro-Bump Relief, Directional Sun Specular,
     * Fresnel Sky Reflection & Selective HDR Light Emission on real 3D geometry.
     * Excludes 2D menus/HUD (where uFogEnabled == 0 or oow >= 0.92). */
    if (uEnhancedLighting > 0.5 && uFogEnabled > 0.5 && vTexCoord.z > 0.0005 && vTexCoord.z < 0.92)
    {
        float viewZ = clamp(1.0 / max(vTexCoord.z, 0.0005), 0.5, 4000.0);
        vec3 viewPos = vec3(vNdcPos.x * viewZ * 0.78, vNdcPos.y * viewZ * 0.585, -viewZ);

        vec3 dpx = dFdx(viewPos);
        vec3 dpy = dFdy(viewPos);
        vec3 rawCross = cross(dpx, dpy);
        float crossLen = length(rawCross);
        vec3 geoN = crossLen > 0.00001 ? (rawCross / crossLen) : vec3(0.0, 1.0, 0.0);
        if (dot(geoN, -viewPos) < 0.0)
        {
            geoN = -geoN;
        }

        /* Micro-surface bump perturbation derived from texture luminance gradient. */
        float texLuma = dot(result.rgb, vec3(0.299, 0.587, 0.114));
        float nearMask = clamp(1.0 - viewZ / 220.0, 0.0, 1.0);
        vec3 txDir = length(dpx) > 0.00001 ? normalize(dpx) : vec3(1.0, 0.0, 0.0);
        vec3 tyDir = length(dpy) > 0.00001 ? normalize(dpy) : vec3(0.0, 1.0, 0.0);
        vec3 bump = (txDir * dFdx(texLuma) + tyDir * dFdy(texLuma)) * (1.25 * nearMask);
        vec3 N = normalize(geoN - clamp(bump, vec3(-0.30), vec3(0.30)));

        vec3 V = normalize(-viewPos);
        vec3 L = normalize(vec3(0.36, 0.78, 0.51));
        vec3 H = normalize(V + L);

        float NdotL = max(dot(N, L), 0.0);
        float NdotV = max(dot(N, V), 0.001);
        float NdotH = max(dot(N, H), 0.0);

        /* Subtle directional relief (deepens shadowed faces, preserves rich contrast). */
        float relief = mix(0.86, 1.07, NdotL);
        /* Crisp specular glint on bright/angled surfaces (car paint, chrome, wet road). */
        float fresnel = pow(1.0 - NdotV, 4.0);
        float spec = pow(NdotH, 48.0) * (0.14 + 0.28 * smoothstep(0.25, 0.85, texLuma));
        vec3 skyTint = mix(vec3(0.38, 0.54, 0.76), uFogColor, 0.50);

        result.rgb = result.rgb * relief
                     + vec3(1.0, 0.96, 0.88) * (spec * nearMask * 0.38)
                     + skyTint * (fresnel * nearMask * 0.12);

        /* Selective HDR emissive lift for true bright lights (headlights, brake lights, sun glint). */
        float maxCh = max(result.r, max(result.g, result.b));
        float minCh = min(result.r, min(result.g, result.b));
        float sat = (maxCh - minCh) / max(maxCh, 0.001);
        float lightPeak = smoothstep(0.86, 1.0, maxCh) * (0.40 + 0.60 * sat);
        result.rgb += result.rgb * (lightPeak * 0.70 * nearMask);
    }
#endif

    result.rgb = mix(uFogColor, result.rgb, 1.0 - (1.0 - vFog) * uFogEnabled);

    FRAG_OUT = result;
}
)";

const char* DISPLAY_VERTEX_BODY = R"(
ATTR vec2 aPosition;
ATTR vec2 aTexCoord;

VARY_OUT vec2 vTexCoord;

void main()
{
    vTexCoord = aTexCoord;
    gl_Position = vec4(aPosition, 0.0, 1.0);
}
)";

const char* DISPLAY_FRAGMENT_BODY = R"(
VARY_IN vec2 vTexCoord;

uniform sampler2D uTextureSampler;
uniform float uGamma;

void main()
{
    vec4 texel = TEX2D(uTextureSampler, vTexCoord);
    texel.rgb = pow(max(texel.rgb, vec3(0.0)), vec3(1.0 / max(uGamma, 0.01)));
    FRAG_OUT = texel;
}
)";

const char* OVERLAY_VERTEX_BODY = R"(
ATTR vec2 aPosition;
ATTR vec2 aTexCoord;
ATTR vec4 aColor;

VARY_OUT vec2 vTexCoord;
VARY_OUT vec2 vScreenCoord;
VARY_OUT vec4 vColor;

void main()
{
    vTexCoord = aTexCoord;
    vScreenCoord = vec2(aPosition.x / 640.0, 1.0 - aPosition.y / 480.0);
    vColor = aColor;
    /* Positions use the native 640x480 game coordinate system. */
    gl_Position = vec4(aPosition.x / 320.0 - 1.0, 1.0 - aPosition.y / 240.0, 0.0, 1.0);
}
)";

const char* OVERLAY_FRAGMENT_BODY = R"(
VARY_IN vec2 vTexCoord;
VARY_IN vec2 vScreenCoord;
VARY_IN vec4 vColor;

uniform sampler2D uTextureSampler;
uniform sampler2D uMirrorSampler;
uniform float uTextureEnabled;
uniform float uMirrorMode;

void main()
{
    vec4 texel = TEX2D(uTextureSampler, vTexCoord);
    if (uMirrorMode > 0.5)
    {
        if (texel.a <= 0.001)
        {
            FRAG_OUT = vec4(TEX2D(uMirrorSampler, vScreenCoord).rgb, 1.0);
            return;
        }
        if (texel.a < 0.99)
        {
            discard;
        }
        FRAG_OUT = vColor * texel;
        return;
    }

    vec4 result = vColor * mix(vec4(1.0), texel, uTextureEnabled);
    if (result.a <= 0.0)
    {
        discard;
    }
    FRAG_OUT = result;
}
)";

constexpr float DISPLAY_TEXTURE_COORDS[4][2] = {
    {0.0F, 1.0F},
    {0.0F, 0.0F},
    {1.0F, 1.0F},
    {1.0F, 0.0F},
};

constexpr float DISPLAY_VERTICES[4][2] = {
    {-1.0F, +1.0F},
    {-1.0F, -1.0F},
    {+1.0F, +1.0F},
    {+1.0F, -1.0F},
};

std::string shaderLog(const platform::GlApi& api, GLuint shader)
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

std::string programLog(const platform::GlApi& api, GLuint program)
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

}

GlBackend::GlBackend(const platform::GlApi& api, platform::GlApiKind kind)
    : m_api(&api), m_kind(kind)
{
}

bool GlBackend::initialize(std::string& error)
{
    if (m_initialized)
    {
        return true;
    }

    m_modernGl = m_api->majorVersion >= 3;
    m_activeTextureUnit = TEXTURE_UNIT;
    m_boundTexture[0] = 0;
    m_boundTexture[1] = 0;
    const auto* version = reinterpret_cast<const char*>(m_api->getString(GL_VERSION));
    const auto* renderer = reinterpret_cast<const char*>(m_api->getString(GL_RENDERER));
    std::printf(
        "video: %s %d.%d (%s / %s, AF: %.0fx, MSAA: %dx, HDR: %s)\n",
        m_kind == platform::GlApiKind::Es ? "OpenGL ES" : "OpenGL",
        m_api->majorVersion,
        m_api->minorVersion,
        renderer != nullptr ? renderer : "?",
        version != nullptr ? version : "?",
        m_api->hasAnisotropy ? m_api->maxAnisotropy : 1.0F,
        m_api->hasMsaa ? m_api->maxSamples : 0,
        m_api->hasFloatTextures ? "RGBA16F" : "RGBA8");

    if (!createPrograms(error))
    {
        if (m_modernGl)
        {
            std::fprintf(stderr, "video: modern GLSL 330/300es shaders failed (%s), falling back to legacy shaders\n", error.c_str());
            m_modernGl = false;
            error.clear();
            if (!createPrograms(error))
            {
                std::fprintf(stderr, "video: shader setup failed (GL error 0x%04X)\n", static_cast<unsigned>(m_api->getError()));
                return false;
            }
        }
        else
        {
            std::fprintf(stderr, "video: shader setup failed (GL error 0x%04X)\n", static_cast<unsigned>(m_api->getError()));
            return false;
        }
    }

    std::string postError;
    if (!m_postProcess.initialize(*m_api, m_kind, postError))
    {
        std::fprintf(stderr, "video: post-processing unavailable (%s), falling back to classic display shader\n", postError.c_str());
    }

    if (nfs::app::config().graphics.renderMode == "remaster")
    {
        std::string pbrError;
        if (!m_pbrRenderer.initialize(*m_api, m_kind, pbrError))
        {
            std::fprintf(stderr, "video: 3D PBR remaster unavailable (%s), falling back to enhanced Glide mode\n", pbrError.c_str());
        }
    }

    m_api->enable(GL_SCISSOR_TEST);
    m_api->disable(GL_DITHER);
    m_api->depthFunc(GL_LEQUAL);
    m_api->pixelStorei(GL_UNPACK_ALIGNMENT, 1);

    const std::uint8_t whitePixel[4] = {255, 255, 255, 255};
    m_api->genTextures(1, &m_overlayWhiteTexture);
    bindTextureId(m_overlayWhiteTexture);
    m_api->texParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    m_api->texParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    m_api->texParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    m_api->texParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    m_api->texImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, whitePixel);
    bindTextureId(0);

    m_textureIds.assign(TEXTURE_MEMORY_SIZE / 4, 0);
    m_gameVertexSource = nullptr;
    m_initialized = true;
    bindGameProgram();
    return true;
}

void GlBackend::shutdown()
{
    if (m_api == nullptr)
    {
        return;
    }

    m_pbrRenderer.shutdown();
    m_postProcess.shutdown();
    destroyTextures();
    destroyTarget();

    if (m_gameProgram != 0)
    {
        m_api->deleteProgram(m_gameProgram);
        m_gameProgram = 0;
    }
    if (m_gameVertexShader != 0)
    {
        m_api->deleteShader(m_gameVertexShader);
        m_gameVertexShader = 0;
    }
    if (m_gameFragmentShader != 0)
    {
        m_api->deleteShader(m_gameFragmentShader);
        m_gameFragmentShader = 0;
    }

    if (m_displayProgram != 0)
    {
        m_api->deleteProgram(m_displayProgram);
        m_displayProgram = 0;
    }
    if (m_displayVertexShader != 0)
    {
        m_api->deleteShader(m_displayVertexShader);
        m_displayVertexShader = 0;
    }
    if (m_displayFragmentShader != 0)
    {
        m_api->deleteShader(m_displayFragmentShader);
        m_displayFragmentShader = 0;
    }

    if (m_overlayProgram != 0)
    {
        m_api->deleteProgram(m_overlayProgram);
        m_overlayProgram = 0;
    }
    if (m_overlayVertexShader != 0)
    {
        m_api->deleteShader(m_overlayVertexShader);
        m_overlayVertexShader = 0;
    }
    if (m_overlayFragmentShader != 0)
    {
        m_api->deleteShader(m_overlayFragmentShader);
        m_overlayFragmentShader = 0;
    }

    for (GLuint& id : m_overlayTextureIds)
    {
        if (id != 0)
        {
            m_api->deleteTextures(1, &id);
        }
    }
    m_overlayTextureIds.clear();
    if (m_overlayWhiteTexture != 0)
    {
        m_api->deleteTextures(1, &m_overlayWhiteTexture);
        m_overlayWhiteTexture = 0;
    }

    m_currentProgram = 0;
    m_gameVertexSource = nullptr;
    m_textureIds.clear();
    m_boundTexture[0] = 0;
    m_boundTexture[1] = 0;
    m_initialized = false;
}

bool GlBackend::compileShader(GLenum type, const std::string& source, GLuint& shader, std::string& error)
{
    shader = m_api->createShader(type);
    if (shader == 0)
    {
        error = "glCreateShader failed";
        return false;
    }

    const GLchar* const text = source.c_str();
    const GLint length = static_cast<GLint>(source.size());
    m_api->shaderSource(shader, 1, &text, &length);
    m_api->compileShader(shader);

    GLint status = 0;
    m_api->getShaderiv(shader, GL_COMPILE_STATUS, &status);
    if (status == 0)
    {
        error = shaderLog(*m_api, shader);
        if (error.empty())
        {
            error = "shader compilation failed";
        }
        return false;
    }

    return true;
}

bool GlBackend::linkProgram(GLuint vertexShader, GLuint fragmentShader, GLuint& program, const char* name, std::string& error)
{
    program = m_api->createProgram();
    if (program == 0)
    {
        error = "glCreateProgram failed";
        return false;
    }

    m_api->attachShader(program, vertexShader);
    m_api->attachShader(program, fragmentShader);
    m_api->linkProgram(program);

    GLint status = 0;
    m_api->getProgramiv(program, GL_LINK_STATUS, &status);
    if (status == 0)
    {
        error = std::string(name) + ": " + programLog(*m_api, program);
        return false;
    }

    return true;
}

bool GlBackend::createPrograms(std::string& error)
{
    const std::string vertexPreambleText = vertexPreamble(m_kind, m_modernGl);
    const std::string fragmentPreambleText = fragmentPreamble(m_kind, m_modernGl);

    if (!compileShader(GL_VERTEX_SHADER, vertexPreambleText + GAME_VERTEX_BODY, m_gameVertexShader, error))
    {
        return false;
    }
    if (!compileShader(GL_FRAGMENT_SHADER, fragmentPreambleText + GAME_FRAGMENT_BODY, m_gameFragmentShader, error))
    {
        return false;
    }
    if (!linkProgram(m_gameVertexShader, m_gameFragmentShader, m_gameProgram, "game program", error))
    {
        return false;
    }

    m_gamePosition = m_api->getAttribLocation(m_gameProgram, "aPosition");
    m_gameTexCoord = m_api->getAttribLocation(m_gameProgram, "aTexCoord");
    m_gameColor = m_api->getAttribLocation(m_gameProgram, "aColor");
    m_gameFog = m_api->getAttribLocation(m_gameProgram, "aFog");
    m_gameMatrix = m_api->getUniformLocation(m_gameProgram, "uMatrix");
    m_gameTextureEnabled = m_api->getUniformLocation(m_gameProgram, "uTextureEnabled");
    m_gameFogEnabled = m_api->getUniformLocation(m_gameProgram, "uFogEnabled");
    m_gameFogColor = m_api->getUniformLocation(m_gameProgram, "uFogColor");
    m_gameEnhancedLighting = m_api->getUniformLocation(m_gameProgram, "uEnhancedLighting");

    if (!compileShader(GL_VERTEX_SHADER, vertexPreambleText + DISPLAY_VERTEX_BODY, m_displayVertexShader, error))
    {
        return false;
    }
    if (!compileShader(GL_FRAGMENT_SHADER, fragmentPreambleText + DISPLAY_FRAGMENT_BODY, m_displayFragmentShader, error))
    {
        return false;
    }
    if (!linkProgram(m_displayVertexShader, m_displayFragmentShader, m_displayProgram, "display program", error))
    {
        return false;
    }

    m_displayPosition = m_api->getAttribLocation(m_displayProgram, "aPosition");
    m_displayTexCoord = m_api->getAttribLocation(m_displayProgram, "aTexCoord");
    m_displayGamma = m_api->getUniformLocation(m_displayProgram, "uGamma");

    m_api->useProgram(m_gameProgram);
    m_api->uniform1i(m_api->getUniformLocation(m_gameProgram, "uTextureSampler"), TEXTURE_UNIT);
    m_api->uniform1f(m_gameTextureEnabled, 0.0F);
    m_api->uniform1f(m_gameFogEnabled, 0.0F);
    m_api->uniform3f(m_gameFogColor, 0.0F, 0.0F, 0.0F);
    if (m_gameEnhancedLighting >= 0)
    {
        m_api->uniform1f(m_gameEnhancedLighting, 0.0F);
    }

    m_api->useProgram(m_displayProgram);
    m_api->uniform1i(m_api->getUniformLocation(m_displayProgram, "uTextureSampler"), TEXTURE_UNIT);
    m_api->uniform1f(m_displayGamma, 1.0F);

    if (!compileShader(GL_VERTEX_SHADER, vertexPreambleText + OVERLAY_VERTEX_BODY, m_overlayVertexShader, error))
    {
        return false;
    }
    if (!compileShader(GL_FRAGMENT_SHADER, fragmentPreambleText + OVERLAY_FRAGMENT_BODY, m_overlayFragmentShader, error))
    {
        return false;
    }
    if (!linkProgram(m_overlayVertexShader, m_overlayFragmentShader, m_overlayProgram, "overlay program", error))
    {
        return false;
    }

    m_overlayPosition = m_api->getAttribLocation(m_overlayProgram, "aPosition");
    m_overlayTexCoord = m_api->getAttribLocation(m_overlayProgram, "aTexCoord");
    m_overlayColor = m_api->getAttribLocation(m_overlayProgram, "aColor");
    m_overlayTextureEnabled = m_api->getUniformLocation(m_overlayProgram, "uTextureEnabled");
    m_overlayMirrorTexture = m_api->getUniformLocation(m_overlayProgram, "uMirrorSampler");
    m_overlayMirrorMode = m_api->getUniformLocation(m_overlayProgram, "uMirrorMode");
    m_api->useProgram(m_overlayProgram);
    m_api->uniform1i(m_api->getUniformLocation(m_overlayProgram, "uTextureSampler"), TEXTURE_UNIT);
    m_api->uniform1i(m_overlayMirrorTexture, MIRROR_TEXTURE_UNIT);
    m_api->uniform1f(m_overlayTextureEnabled, 0.0F);
    m_api->uniform1f(m_overlayMirrorMode, 0.0F);

    m_api->useProgram(0);
    m_currentProgram = 0;

    return true;
}

bool GlBackend::windowPixels(int& width, int& height) const
{
    width = 0;
    height = 0;
    if (!nfs::app::g_window)
    {
        return false;
    }

    nfs::app::g_window->sizeInPixels(width, height);
    return width > 0 && height > 0;
}

bool GlBackend::syncWindowSize()
{
    int width = 0;
    int height = 0;
    if (!windowPixels(width, height))
    {
        return false;
    }

    m_windowWidth = width;
    m_windowHeight = height;

    const bool fixedTarget = nfs::app::g_displayMode == nfs::app::DISPLAY_MODE_INTEGER_SCALING ||
                             nfs::app::g_displayMode == nfs::app::DISPLAY_MODE_BILINEAR_640X480;
    int targetHeight = fixedTarget ? 480 : std::min(width, height);
    if (!fixedTarget && useEnhancedGraphics())
    {
        const float scale = std::clamp(nfs::app::config().graphics.renderScale, 1.0F, 2.0F);
        targetHeight = std::min(4096, static_cast<int>(static_cast<float>(targetHeight) * scale + 0.5F));
    }
    if (targetHeight == m_targetHeight && m_framebuffer != 0)
    {
        return false;
    }

    recreateTarget(targetHeight);
    return true;
}

void GlBackend::destroyMirrorTargets()
{
    for (std::int32_t index = 0; index < MIRROR_TARGET_COUNT; ++index)
    {
        if (m_mirrorDepthBuffers[index] != 0)
        {
            m_api->deleteRenderbuffers(1, &m_mirrorDepthBuffers[index]);
            m_mirrorDepthBuffers[index] = 0;
        }
        if (m_mirrorColorTextures[index] != 0)
        {
            m_api->deleteTextures(1, &m_mirrorColorTextures[index]);
            m_mirrorColorTextures[index] = 0;
        }
        if (m_mirrorFramebuffers[index] != 0)
        {
            m_api->deleteFramebuffers(1, &m_mirrorFramebuffers[index]);
            m_mirrorFramebuffers[index] = 0;
        }
    }
    m_activeTarget = 0;
}

void GlBackend::destroyTarget()
{
    destroyMirrorTargets();
    if (m_msaaDepthBuffer != 0)
    {
        m_api->deleteRenderbuffers(1, &m_msaaDepthBuffer);
        m_msaaDepthBuffer = 0;
    }
    if (m_msaaColorBuffer != 0)
    {
        m_api->deleteRenderbuffers(1, &m_msaaColorBuffer);
        m_msaaColorBuffer = 0;
    }
    if (m_msaaFramebuffer != 0)
    {
        m_api->deleteFramebuffers(1, &m_msaaFramebuffer);
        m_msaaFramebuffer = 0;
    }
    m_activeMsaaSamples = 0;
    m_hdrTarget = false;

    if (m_depthTexture != 0)
    {
        m_api->deleteTextures(1, &m_depthTexture);
        m_depthTexture = 0;
    }
    if (m_depthBuffer != 0)
    {
        m_api->deleteRenderbuffers(1, &m_depthBuffer);
        m_depthBuffer = 0;
    }
    if (m_colorTexture != 0)
    {
        m_api->deleteTextures(1, &m_colorTexture);
        m_colorTexture = 0;
    }
    if (m_framebuffer != 0)
    {
        m_api->deleteFramebuffers(1, &m_framebuffer);
        m_framebuffer = 0;
    }
    m_targetHeight = 0;
}

bool GlBackend::checkTarget()
{
    if (m_framebuffer == 0)
    {
        return false;
    }

    return m_api->checkFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
}

GLuint GlBackend::mainFramebuffer() const
{
    return m_msaaFramebuffer != 0 ? m_msaaFramebuffer : m_framebuffer;
}

GLuint GlBackend::activeFramebuffer() const
{
    if (m_activeTarget <= 0 || m_activeTarget > MIRROR_TARGET_COUNT)
    {
        return mainFramebuffer();
    }
    return m_mirrorFramebuffers[m_activeTarget - 1];
}

void GlBackend::resolveMsaaTarget()
{
    if (m_msaaFramebuffer == 0 || m_framebuffer == 0 || m_targetHeight <= 0 || m_api->blitFramebuffer == nullptr)
    {
        return;
    }

    const std::int32_t targetWidth = m_targetHeight * 4 / 3;
    /* glBlitFramebuffer respects GL_SCISSOR_TEST; disable it so the full frame resolves. */
    m_api->disable(GL_SCISSOR_TEST);
    m_api->bindFramebuffer(GL_READ_FRAMEBUFFER_ENUM, m_msaaFramebuffer);
    m_api->bindFramebuffer(GL_DRAW_FRAMEBUFFER_ENUM, m_framebuffer);
    m_api->blitFramebuffer(0, 0, targetWidth, m_targetHeight, 0, 0, targetWidth, m_targetHeight, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    if (m_depthTexture != 0)
    {
        m_api->blitFramebuffer(0, 0, targetWidth, m_targetHeight, 0, 0, targetWidth, m_targetHeight, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
    }
    m_api->bindFramebuffer(GL_FRAMEBUFFER, m_framebuffer);
    m_api->enable(GL_SCISSOR_TEST);
}

bool GlBackend::createMirrorTargets(std::int32_t width, std::int32_t height)
{
    for (std::int32_t index = 0; index < MIRROR_TARGET_COUNT; ++index)
    {
        m_api->genFramebuffers(1, &m_mirrorFramebuffers[index]);
        m_api->bindFramebuffer(GL_FRAMEBUFFER, m_mirrorFramebuffers[index]);

        m_api->genTextures(1, &m_mirrorColorTextures[index]);
        bindTextureId(m_mirrorColorTextures[index]);
        m_api->texImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        m_api->texParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        m_api->texParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        m_api->texParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        m_api->texParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        m_api->framebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_mirrorColorTextures[index], 0);
        bindTextureId(0);

        m_api->genRenderbuffers(1, &m_mirrorDepthBuffers[index]);
        m_api->bindRenderbuffer(GL_RENDERBUFFER, m_mirrorDepthBuffers[index]);
        if (m_kind == platform::GlApiKind::Es && !m_modernGl)
        {
            m_api->renderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT16, width, height);
        }
        else
        {
            m_api->renderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24_ENUM, width, height);
        }
        m_api->framebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, m_mirrorDepthBuffers[index]);
        m_api->bindRenderbuffer(GL_RENDERBUFFER, 0);

        if (m_api->checkFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        {
            std::fprintf(stderr, "video: incomplete mirror framebuffer at %dx%d\n", width, height);
            destroyMirrorTargets();
            m_api->bindFramebuffer(GL_FRAMEBUFFER, mainFramebuffer());
            return false;
        }
    }
    m_api->bindFramebuffer(GL_FRAMEBUFFER, mainFramebuffer());
    return true;
}

void GlBackend::recreateTarget(int height)
{
    destroyTarget();

    const std::int32_t width = height * 4 / 3;
    m_targetHeight = height;

    const bool enhanced = useEnhancedGraphics();
    const GLint magFilter = (enhanced || nfs::app::g_displayMode == nfs::app::DISPLAY_MODE_BILINEAR_640X480)
                                ? GL_LINEAR
                                : GL_NEAREST;

    m_api->genFramebuffers(1, &m_framebuffer);
    m_api->bindFramebuffer(GL_FRAMEBUFFER, m_framebuffer);

    m_api->genTextures(1, &m_colorTexture);
    bindTextureId(m_colorTexture);
    m_api->texParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, magFilter);
    m_api->texParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    m_api->texParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    m_api->texParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    /* Prefer GL_RGBA16F HDR color texture in enhanced/remaster mode, fall back to GL_RGBA8. */
    bool colorOk = false;
    if (enhanced && m_api->hasFloatTextures)
    {
        m_api->texImage2D(GL_TEXTURE_2D, 0, static_cast<GLint>(GL_RGBA16F_ENUM), width, height, 0, GL_RGBA, GL_HALF_FLOAT_ENUM, nullptr);
        m_api->framebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_colorTexture, 0);
        if (checkTarget())
        {
            colorOk = true;
            m_hdrTarget = true;
        }
    }
    if (!colorOk)
    {
        m_api->texImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        m_api->framebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_colorTexture, 0);
        m_hdrTarget = false;
    }
    bindTextureId(0);

    /* Attach a readable GL_DEPTH_COMPONENT24 depth texture for SSAO/SSR when supported. */
    bool depthAttached = false;
    if (enhanced && m_api->hasDepthTexture)
    {
        m_api->genTextures(1, &m_depthTexture);
        bindTextureId(m_depthTexture);
        m_api->texParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        m_api->texParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        m_api->texParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        m_api->texParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        m_api->texImage2D(
            GL_TEXTURE_2D,
            0,
            static_cast<GLint>(GL_DEPTH_COMPONENT24_ENUM),
            width,
            height,
            0,
            GL_DEPTH_COMPONENT,
            GL_UNSIGNED_INT,
            nullptr);
        m_api->framebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, m_depthTexture, 0);
        bindTextureId(0);

        if (checkTarget())
        {
            depthAttached = true;
        }
        else
        {
            m_api->framebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, 0, 0);
            m_api->deleteTextures(1, &m_depthTexture);
            m_depthTexture = 0;
        }
    }

    if (!depthAttached)
    {
        m_api->genRenderbuffers(1, &m_depthBuffer);
        m_api->bindRenderbuffer(GL_RENDERBUFFER, m_depthBuffer);
        if (m_kind == platform::GlApiKind::Es && !m_modernGl)
        {
            m_api->renderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT16, width, height);
        }
        else
        {
            m_api->renderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24_ENUM, width, height);
        }
        m_api->framebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, m_depthBuffer);
        m_api->bindRenderbuffer(GL_RENDERBUFFER, 0);
    }

    if (!checkTarget())
    {
        /* Final safety fallback: downgrade color texture from HDR16F to RGBA8 and retry. */
        if (m_hdrTarget)
        {
            bindTextureId(m_colorTexture);
            m_api->texImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            bindTextureId(0);
            m_hdrTarget = false;
        }
        if (!checkTarget())
        {
            std::fprintf(stderr, "video: incomplete framebuffer at %dx%d\n", width, height);
            destroyTarget();
            return;
        }
    }

    /* Optional Hardware MSAA render target (resolved into m_framebuffer before post-processing). */
    const int requestedMsaa = enhanced ? nfs::app::config().graphics.msaa : 0;
    if (requestedMsaa >= 2 && m_api->hasMsaa && m_api->renderbufferStorageMultisample != nullptr)
    {
        constexpr GLenum GL_RGBA8_ENUM = 0x8058;
        const int samples = std::min(requestedMsaa, m_api->maxSamples);
        const GLenum colorFmt = m_hdrTarget ? GL_RGBA16F_ENUM : GL_RGBA8_ENUM;

        m_api->genFramebuffers(1, &m_msaaFramebuffer);
        m_api->bindFramebuffer(GL_FRAMEBUFFER, m_msaaFramebuffer);

        m_api->genRenderbuffers(1, &m_msaaColorBuffer);
        m_api->bindRenderbuffer(GL_RENDERBUFFER, m_msaaColorBuffer);
        m_api->renderbufferStorageMultisample(GL_RENDERBUFFER, samples, colorFmt, width, height);
        m_api->framebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, m_msaaColorBuffer);

        m_api->genRenderbuffers(1, &m_msaaDepthBuffer);
        m_api->bindRenderbuffer(GL_RENDERBUFFER, m_msaaDepthBuffer);
        m_api->renderbufferStorageMultisample(GL_RENDERBUFFER, samples, GL_DEPTH_COMPONENT24_ENUM, width, height);
        m_api->framebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, m_msaaDepthBuffer);
        m_api->bindRenderbuffer(GL_RENDERBUFFER, 0);

        if (m_api->checkFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE)
        {
            m_activeMsaaSamples = samples;
        }
        else
        {
            m_api->deleteRenderbuffers(1, &m_msaaDepthBuffer);
            m_api->deleteRenderbuffers(1, &m_msaaColorBuffer);
            m_api->deleteFramebuffers(1, &m_msaaFramebuffer);
            m_msaaDepthBuffer = 0;
            m_msaaColorBuffer = 0;
            m_msaaFramebuffer = 0;
            m_activeMsaaSamples = 0;
        }
        m_api->bindFramebuffer(GL_FRAMEBUFFER, mainFramebuffer());
    }

    if (!createMirrorTargets(width, height))
    {
        destroyTarget();
    }
}

void GlBackend::setClip(std::int32_t minX, std::int32_t minY, std::int32_t maxX, std::int32_t maxY)
{
    if (m_targetHeight == 0)
    {
        return;
    }

    const float ratio = static_cast<float>(m_targetHeight) / 480.0F;

    const std::int32_t scaledMinX = static_cast<std::int32_t>(static_cast<float>(minX) * ratio);
    const std::int32_t scaledMinY = static_cast<std::int32_t>(static_cast<float>(minY) * ratio);
    const std::int32_t scaledMaxX = static_cast<std::int32_t>(static_cast<float>(maxX) * ratio + 0.5F);
    const std::int32_t scaledMaxY = static_cast<std::int32_t>(static_cast<float>(maxY) * ratio + 0.5F);

    setViewport(scaledMinX, m_targetHeight - scaledMaxY, scaledMaxX - scaledMinX, scaledMaxY - scaledMinY);
    setScissor(scaledMinX, m_targetHeight - scaledMaxY, scaledMaxX - scaledMinX, scaledMaxY - scaledMinY);
    m_api->lineWidth(2.0F * ratio);

    float matrix[16] = {};
    matrix[0] = 1.0F;
    matrix[5] = 1.0F;
    matrix[10] = 1.0F;
    matrix[15] = 1.0F;

    constexpr float nearPlane = -1.0F;
    constexpr float farPlane = 0.0F;

    const float rightLeft = static_cast<float>(scaledMaxX - scaledMinX);
    const float topBottom = static_cast<float>(scaledMinY - scaledMaxY);
    const float farNear = farPlane - nearPlane;

    matrix[0] = 2.0F / rightLeft;
    matrix[5] = 2.0F / topBottom;
    matrix[10] = -2.0F / farNear;
    matrix[12] = -static_cast<float>(scaledMinX + scaledMaxX) / rightLeft;
    matrix[13] = -static_cast<float>(scaledMaxY + scaledMinY) / topBottom;
    matrix[14] = -(farPlane + nearPlane) / farNear;

    matrix[0] *= ratio;
    matrix[5] *= ratio;

    if (m_currentProgram != m_gameProgram)
    {
        m_api->useProgram(m_gameProgram);
        m_currentProgram = m_gameProgram;
    }
    m_api->uniformMatrix4fv(m_gameMatrix, 1, GL_FALSE, matrix);
}

void GlBackend::clear(std::uint32_t color, std::uint8_t alpha, std::uint16_t depth)
{
    const float red = static_cast<float>((color & 0x00FF0000u) >> 16) / 255.0F;
    const float green = static_cast<float>((color & 0x0000FF00u) >> 8) / 255.0F;
    const float blue = static_cast<float>(color & 0x000000FFu) / 255.0F;
    const float clearAlpha = static_cast<float>(alpha) / 255.0F;
    const float clearDepth = static_cast<float>(depth) / 65535.0F;

    m_api->clearColor(red, green, blue, clearAlpha);
    if (m_kind == platform::GlApiKind::Es)
    {
        if (m_api->clearDepthf != nullptr)
        {
            m_api->clearDepthf(clearDepth);
        }
    }
    else if (m_api->clearDepth != nullptr)
    {
        m_api->clearDepth(static_cast<double>(clearDepth));
    }
    m_api->clear(GL_DEPTH_BUFFER_BIT | GL_COLOR_BUFFER_BIT);
}

void GlBackend::setBlend(std::int32_t destinationFactor)
{
    switch (destinationFactor)
    {
    case GR_BLEND_ONE:
        m_blendDestination = GL_ONE;
        break;
    case GR_BLEND_ONE_MINUS_SRC_ALPHA:
        m_blendDestination = GL_ONE_MINUS_SRC_ALPHA;
        break;
    default:
        break;
    }

    m_api->blendFunc(GL_SRC_ALPHA, m_blendDestination);
}

void GlBackend::setDepthMask(bool enabled)
{
    m_depthMask = enabled;
    m_api->depthMask(enabled ? GL_TRUE : GL_FALSE);
}

void GlBackend::setTextureEnabled(bool enabled)
{
    if (m_currentProgram != m_gameProgram)
    {
        m_api->useProgram(m_gameProgram);
        m_currentProgram = m_gameProgram;
    }
    m_api->uniform1f(m_gameTextureEnabled, enabled ? 1.0F : 0.0F);
}

void GlBackend::setFogEnabled(bool enabled)
{
    if (m_currentProgram != m_gameProgram)
    {
        m_api->useProgram(m_gameProgram);
        m_currentProgram = m_gameProgram;
    }
    m_api->uniform1f(m_gameFogEnabled, enabled ? 1.0F : 0.0F);
}

void GlBackend::setFogColor(float red, float green, float blue)
{
    if (m_currentProgram != m_gameProgram)
    {
        m_api->useProgram(m_gameProgram);
        m_currentProgram = m_gameProgram;
    }
    m_api->uniform3f(m_gameFogColor, red, green, blue);
}

void GlBackend::setGamma(float gamma)
{
    m_gamma = gamma;
    m_api->useProgram(m_displayProgram);
    m_api->uniform1f(m_displayGamma, gamma);
    restoreProgram();
}

void GlBackend::bindGameProgram()
{
    m_api->useProgram(m_gameProgram);
    m_currentProgram = m_gameProgram;
    m_gameVertexSource = nullptr;

    m_api->bindFramebuffer(GL_FRAMEBUFFER, activeFramebuffer());
    m_api->enable(GL_DEPTH_TEST);
    m_api->enable(GL_BLEND);
    m_api->blendFunc(GL_SRC_ALPHA, m_blendDestination);
    m_api->depthMask(m_depthMask ? GL_TRUE : GL_FALSE);

    if (m_gameEnhancedLighting >= 0)
    {
        const bool enableLighting = m_modernGl &&
                                    useEnhancedGraphics() &&
                                    nfs::app::config().graphics.perPixelLighting &&
                                    nfs::remaster::sceneBridge().snapshot().inRace;
        m_api->uniform1f(m_gameEnhancedLighting, enableLighting ? 1.0F : 0.0F);
    }

    if (m_displayPosition >= 0)
    {
        m_api->disableVertexAttribArray(static_cast<GLuint>(m_displayPosition));
    }
    if (m_displayTexCoord >= 0)
    {
        m_api->disableVertexAttribArray(static_cast<GLuint>(m_displayTexCoord));
    }

    if (m_gamePosition >= 0)
    {
        m_api->enableVertexAttribArray(static_cast<GLuint>(m_gamePosition));
    }
    if (m_gameTexCoord >= 0)
    {
        m_api->enableVertexAttribArray(static_cast<GLuint>(m_gameTexCoord));
    }
    if (m_gameColor >= 0)
    {
        m_api->enableVertexAttribArray(static_cast<GLuint>(m_gameColor));
    }
    if (m_gameFog >= 0)
    {
        m_api->enableVertexAttribArray(static_cast<GLuint>(m_gameFog));
    }
}

void GlBackend::bindDisplayProgram()
{
    m_api->useProgram(m_displayProgram);
    m_currentProgram = m_displayProgram;
    m_gameVertexSource = nullptr;

    m_api->bindFramebuffer(GL_FRAMEBUFFER, 0);
    m_api->disable(GL_DEPTH_TEST);
    m_api->disable(GL_BLEND);

    if (m_gamePosition >= 0)
    {
        m_api->disableVertexAttribArray(static_cast<GLuint>(m_gamePosition));
    }
    if (m_gameTexCoord >= 0)
    {
        m_api->disableVertexAttribArray(static_cast<GLuint>(m_gameTexCoord));
    }
    if (m_gameColor >= 0)
    {
        m_api->disableVertexAttribArray(static_cast<GLuint>(m_gameColor));
    }
    if (m_gameFog >= 0)
    {
        m_api->disableVertexAttribArray(static_cast<GLuint>(m_gameFog));
    }

    if (m_displayPosition >= 0)
    {
        m_api->enableVertexAttribArray(static_cast<GLuint>(m_displayPosition));
        m_api->vertexAttribPointer(static_cast<GLuint>(m_displayPosition), 2, GL_FLOAT, GL_FALSE, 0, DISPLAY_VERTICES);
    }
    if (m_displayTexCoord >= 0)
    {
        m_api->enableVertexAttribArray(static_cast<GLuint>(m_displayTexCoord));
        m_api->vertexAttribPointer(static_cast<GLuint>(m_displayTexCoord), 2, GL_FLOAT, GL_FALSE, 0, DISPLAY_TEXTURE_COORDS);
    }
}

void GlBackend::restoreProgram()
{
    m_api->useProgram(m_currentProgram);
}

void GlBackend::setGameVertexPointers(const BatchVertex* vertices)
{
    if (m_gameVertexSource == vertices)
    {
        return;
    }

    const GLsizei stride = static_cast<GLsizei>(sizeof(BatchVertex));
    const auto* base = reinterpret_cast<const std::uint8_t*>(vertices);
    if (m_gamePosition >= 0)
    {
        m_api->vertexAttribPointer(static_cast<GLuint>(m_gamePosition), 3, GL_FLOAT, GL_FALSE, stride, base + offsetof(BatchVertex, x));
    }
    if (m_gameTexCoord >= 0)
    {
        m_api->vertexAttribPointer(static_cast<GLuint>(m_gameTexCoord), 3, GL_FLOAT, GL_FALSE, stride, base + offsetof(BatchVertex, s));
    }
    if (m_gameColor >= 0)
    {
        m_api->vertexAttribPointer(static_cast<GLuint>(m_gameColor), 4, GL_UNSIGNED_BYTE, GL_TRUE, stride, base + offsetof(BatchVertex, r));
    }
    if (m_gameFog >= 0)
    {
        m_api->vertexAttribPointer(static_cast<GLuint>(m_gameFog), 1, GL_UNSIGNED_BYTE, GL_TRUE, stride, base + offsetof(BatchVertex, fog));
    }
    m_gameVertexSource = vertices;
}

void GlBackend::drawTriangles(const BatchVertex* vertices, std::size_t count)
{
    if (!m_initialized || m_framebuffer == 0 || vertices == nullptr || count == 0)
    {
        return;
    }

    if (m_currentProgram != m_gameProgram)
    {
        bindGameProgram();
    }

    setGameVertexPointers(vertices);
    m_api->drawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(count));
}

void GlBackend::drawLines(const BatchVertex* vertices, std::size_t count)
{
    if (!m_initialized || m_framebuffer == 0 || vertices == nullptr || count == 0)
    {
        return;
    }

    if (m_currentProgram != m_gameProgram)
    {
        bindGameProgram();
    }

    setGameVertexPointers(vertices);
    m_api->drawArrays(GL_LINES, 0, static_cast<GLsizei>(count));
}

void GlBackend::clearUnusedArea(const DisplayRect& display)
{
    if (display.x == 0 && display.y == 0 && display.width == m_windowWidth && display.height == m_windowHeight)
    {
        return;
    }

    /* Clear only the letterbox/pillarbox bars; a full-screen clear would also
     * touch the central region that the display quad overwrites right away. */
    const std::int32_t visibleY = m_windowHeight - display.height - display.y;
    m_api->clearColor(0.0F, 0.0F, 0.0F, 1.0F);

    if (display.x > 0)
    {
        setScissor(0, 0, display.x, m_windowHeight);
        m_api->clear(GL_COLOR_BUFFER_BIT);
    }
    const std::int32_t rightWidth = m_windowWidth - display.width - display.x;
    if (rightWidth > 0)
    {
        setScissor(display.x + display.width, 0, rightWidth, m_windowHeight);
        m_api->clear(GL_COLOR_BUFFER_BIT);
    }
    if (visibleY > 0)
    {
        setScissor(display.x, 0, display.width, visibleY);
        m_api->clear(GL_COLOR_BUFFER_BIT);
    }
    const std::int32_t topHeight = m_windowHeight - visibleY - display.height;
    if (topHeight > 0)
    {
        setScissor(display.x, visibleY + display.height, display.width, topHeight);
        m_api->clear(GL_COLOR_BUFFER_BIT);
    }
}

bool GlBackend::swap()
{
    if (!m_initialized)
    {
        return false;
    }

    const GLint viewport[4] = {m_viewport[0], m_viewport[1], m_viewport[2], m_viewport[3]};
    const GLint scissorBox[4] = {m_scissor[0], m_scissor[1], m_scissor[2], m_scissor[3]};

    int width = 0;
    int height = 0;
    windowPixels(width, height);
    const bool sizeChanged = width != m_windowWidth || height != m_windowHeight;
    m_windowWidth = width;
    m_windowHeight = height;

    const DisplayRect display = displayRectForMode(width, height, nfs::app::g_displayMode);

    renderRemasterIfNeeded();
    resolveMsaaTarget();

    if (useEnhancedGraphics() && m_postProcess.ready() && m_targetHeight > 0)
    {
        m_api->bindFramebuffer(GL_FRAMEBUFFER, 0);
        m_api->disable(GL_DEPTH_TEST);
        m_api->disable(GL_BLEND);

        if (m_gamePosition >= 0)
        {
            m_api->disableVertexAttribArray(static_cast<GLuint>(m_gamePosition));
        }
        if (m_gameTexCoord >= 0)
        {
            m_api->disableVertexAttribArray(static_cast<GLuint>(m_gameTexCoord));
        }
        if (m_gameColor >= 0)
        {
            m_api->disableVertexAttribArray(static_cast<GLuint>(m_gameColor));
        }
        if (m_gameFog >= 0)
        {
            m_api->disableVertexAttribArray(static_cast<GLuint>(m_gameFog));
        }

        clearUnusedArea(display);

        const nfs::app::GraphicsConfig& gfx = nfs::app::config().graphics;
        const nfs::remaster::SceneFrame liveScene = nfs::remaster::sceneBridge().snapshot();
        float speedFactor = 0.0F;
        if (liveScene.inRace && !liveScene.cars.empty())
        {
            speedFactor = std::clamp(std::fabs(liveScene.cars[0].speedMetersPerSec) / 75.0F, 0.0F, 1.0F);
        }

        PostProcessSettings settings;
        settings.enabled = true;
        settings.inRace = liveScene.inRace;
        settings.rainEnabled = liveScene.environment.rainEnabled;
        settings.nightMode = liveScene.environment.nightMode;
        settings.ssao = gfx.ssao;
        settings.ssaoIntensity = gfx.ssaoIntensity;
        settings.ssr = gfx.ssr;
        settings.ssrIntensity = gfx.ssrIntensity;
        settings.fxaa = gfx.fxaa;
        settings.bloom = gfx.bloom;
        settings.bloomIntensity = gfx.bloomIntensity;
        settings.sharpen = gfx.sharpen;
        settings.sharpenIntensity = gfx.sharpenIntensity;
        settings.motionBlur = gfx.motionBlur;
        settings.motionBlurIntensity = gfx.motionBlurIntensity;
        settings.speedFactor = speedFactor;
        settings.exposure = gfx.exposure;
        settings.toneMappingMode = gfx.toneMapping == "reinhard" ? 2 : (gfx.toneMapping == "aces" ? 1 : 0);
        settings.gamma = m_gamma;

        const std::int32_t targetWidth = m_targetHeight * 4 / 3;
        m_postProcess.execute(
            m_colorTexture,
            m_depthTexture,
            targetWidth,
            m_targetHeight,
            display.x,
            height - display.height - display.y,
            display.width,
            display.height,
            settings);

        /* PostProcessPipeline mutates GL program, texture bindings, and viewport. */
        m_currentProgram = 0;
        m_activeTextureUnit = TEXTURE_UNIT;
        m_boundTexture[0] = 0;
        m_boundTexture[1] = 0;
    }
    else
    {
        bindDisplayProgram();
        clearUnusedArea(display);

        setViewport(display.x, height - display.height - display.y, display.width, display.height);
        setScissor(display.x, height - display.height - display.y, display.width, display.height);

        bindTextureId(m_colorTexture);
        m_api->drawArrays(GL_TRIANGLE_STRIP, 0, 4);
        bindTextureId(0);
    }

    if (nfs::app::g_window)
    {
        SDL_GL_SwapWindow(nfs::app::g_window->handle());
    }

    m_remasterRenderedThisFrame = false;

    bool resized = false;
    if (sizeChanged || nfs::app::g_windowResized)
    {
        nfs::app::g_windowResized = false;
        resized = syncWindowSize();
    }

    bindGameProgram();

    if (!resized)
    {
        setViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
        setScissor(scissorBox[0], scissorBox[1], scissorBox[2], scissorBox[3]);
    }

    return resized;
}

GLuint GlBackend::acquireTexture(std::uint32_t address)
{
    const std::uint32_t slot = address >> 2;
    if (slot >= m_textureIds.size())
    {
        return 0;
    }

    GLuint& id = m_textureIds[slot];
    if (id == 0)
    {
        m_textureStorage.erase(slot);
        m_api->genTextures(1, &id);
        bindTextureId(id);
        setTextureFiltering();
    }
    else
    {
        bindTextureId(id);
    }

    return id;
}

bool GlBackend::useEnhancedGraphics() const
{
    return nfs::app::config().graphics.renderMode != "classic";
}

void GlBackend::renderRemasterIfNeeded()
{
    if (m_remasterRenderedThisFrame ||
        nfs::app::config().graphics.renderMode != "remaster" ||
        !m_pbrRenderer.ready() ||
        m_targetHeight <= 0 ||
        m_framebuffer == 0)
    {
        return;
    }

    const nfs::remaster::SceneFrame scene = nfs::remaster::sceneBridge().snapshot();
    if (!scene.inRace)
    {
        return;
    }

    const std::int32_t targetWidth = m_targetHeight * 4 / 3;
    m_pbrRenderer.renderScene(scene, mainFramebuffer(), targetWidth, m_targetHeight);
    m_remasterRenderedThisFrame = true;
    m_currentProgram = 0;
    m_activeTextureUnit = TEXTURE_UNIT;
    m_boundTexture[0] = 0;
    m_boundTexture[1] = 0;
}

void GlBackend::setTextureFiltering()
{
    m_api->texParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    m_api->texParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    m_api->texParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    m_api->texParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

void GlBackend::applyTextureMipAndAniso(std::uint32_t width, std::uint32_t height)
{
    if (!useEnhancedGraphics())
    {
        return;
    }

    const bool isPowerOfTwo = width > 0 && height > 0 &&
                              (width & (width - 1u)) == 0 &&
                              (height & (height - 1u)) == 0;
    const bool allowMipmaps = m_api->hasMipmapGeneration &&
                              (m_kind == platform::GlApiKind::Desktop || m_api->majorVersion >= 3 || isPowerOfTwo);
    if (allowMipmaps)
    {
        m_api->generateMipmap(GL_TEXTURE_2D);
        m_api->texParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    }
    else
    {
        m_api->texParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    }

    if (m_api->hasAnisotropy && m_api->texParameterf != nullptr)
    {
        constexpr GLenum TEXTURE_MAX_ANISOTROPY_EXT = 0x84FE;
        const float requested = static_cast<float>(std::clamp(nfs::app::config().graphics.anisotropy, 1, 16));
        const float clamped = std::min(requested, m_api->maxAnisotropy);
        m_api->texParameterf(GL_TEXTURE_2D, TEXTURE_MAX_ANISOTROPY_EXT, clamped);

        /* Negative mip LOD bias keeps distant road and car textures crisp when paired with AF. */
        if (allowMipmaps && m_kind == platform::GlApiKind::Desktop)
        {
            constexpr GLenum TEXTURE_LOD_BIAS = 0x8501;
            m_api->texParameterf(GL_TEXTURE_2D, TEXTURE_LOD_BIAS, -0.5F);
        }
    }
}

void GlBackend::destroyTextures()
{
    for (GLuint& id : m_textureIds)
    {
        if (id != 0)
        {
            m_api->deleteTextures(1, &id);
            id = 0;
        }
    }
    m_textureIds.clear();
    m_textureStorage.clear();
    m_paletteBuffer.clear();
    m_boundTexture[0] = 0;
    m_boundTexture[1] = 0;
    m_gameVertexSource = nullptr;
}

void GlBackend::setViewport(GLint x, GLint y, GLsizei width, GLsizei height)
{
    m_viewport[0] = x;
    m_viewport[1] = y;
    m_viewport[2] = width;
    m_viewport[3] = height;
    m_api->viewport(x, y, width, height);
}

void GlBackend::setScissor(GLint x, GLint y, GLsizei width, GLsizei height)
{
    m_scissor[0] = x;
    m_scissor[1] = y;
    m_scissor[2] = width;
    m_scissor[3] = height;
    m_api->scissor(x, y, width, height);
}

void GlBackend::setActiveTextureUnit(std::int32_t unit)
{
    if (m_activeTextureUnit == unit)
    {
        return;
    }
    m_activeTextureUnit = unit;
    m_api->activeTexture(static_cast<GLenum>(GL_TEXTURE0) + static_cast<GLenum>(unit));
}

void GlBackend::bindTextureId(GLuint id)
{
    GLuint& bound = m_boundTexture[static_cast<std::size_t>(m_activeTextureUnit)];
    if (bound == id)
    {
        return;
    }
    bound = id;
    m_api->bindTexture(GL_TEXTURE_2D, id);
}

void GlBackend::uploadTexture(std::uint32_t address, std::int32_t format, std::uint32_t width, std::uint32_t height, const void* data)
{
    if (!m_initialized || width == 0 || height == 0 || width > MAX_TEXTURE_DIMENSION || height > MAX_TEXTURE_DIMENSION)
    {
        return;
    }

    if (acquireTexture(address) == 0)
    {
        return;
    }

    const GLsizei textureWidth = static_cast<GLsizei>(width);
    const GLsizei textureHeight = static_cast<GLsizei>(height);
    switch (format)
    {
    case GR_TEXFMT_RGB_565:
        m_api->texImage2D(GL_TEXTURE_2D, 0, GL_RGB, textureWidth, textureHeight, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, data);
        m_textureStorage[address >> 2] = TextureStorage{width, height, format};
        applyTextureMipAndAniso(width, height);
        break;
    case GR_TEXFMT_ARGB_1555:
        m_api->texImage2D(GL_TEXTURE_2D, 0, GL_RGBA, textureWidth, textureHeight, 0, GL_RGBA, GL_UNSIGNED_SHORT_5_5_5_1, data);
        m_textureStorage[address >> 2] = TextureStorage{width, height, format};
        applyTextureMipAndAniso(width, height);
        break;
    case GR_TEXFMT_ARGB_4444:
        m_api->texImage2D(GL_TEXTURE_2D, 0, GL_RGBA, textureWidth, textureHeight, 0, GL_RGBA, GL_UNSIGNED_SHORT_4_4_4_4, data);
        m_textureStorage[address >> 2] = TextureStorage{width, height, format};
        applyTextureMipAndAniso(width, height);
        break;
    default:
        /* Paletted textures get their image when a palette is selected. */
        break;
    }
}

void GlBackend::uploadPalettedTexture(
    std::uint32_t address,
    std::uint32_t width,
    std::uint32_t height,
    const std::uint8_t* indices,
    const std::uint32_t* paletteRgba)
{
    if (!m_initialized || indices == nullptr || paletteRgba == nullptr ||
        width == 0 || height == 0 || width > MAX_TEXTURE_DIMENSION || height > MAX_TEXTURE_DIMENSION)
    {
        return;
    }

    if (acquireTexture(address) == 0)
    {
        return;
    }

    const std::size_t pixelCount = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    if (m_paletteBuffer.size() < pixelCount)
    {
        m_paletteBuffer.resize(pixelCount);
    }
    for (std::size_t index = 0; index < pixelCount; ++index)
    {
        m_paletteBuffer[index] = paletteRgba[indices[index]];
    }

    const nfs::app::GraphicsConfig& gfx = nfs::app::config().graphics;
    const std::uint32_t slot = address >> 2;
    if (useEnhancedGraphics() && (gfx.hdTextures || gfx.dumpTextures))
    {
        const auto* rgbaBytes = reinterpret_cast<const std::uint8_t*>(m_paletteBuffer.data());
        const std::uint64_t hash = nfs::game::hashTextureRgba(width, height, rgbaBytes, pixelCount * 4u);
        if (gfx.dumpTextures)
        {
            nfs::game::texturePackManager().dumpTexture(hash, width, height, rgbaBytes);
        }
        if (gfx.hdTextures)
        {
            if (const nfs::game::HdTextureImage* hd = nfs::game::texturePackManager().findReplacement(hash))
            {
                m_api->texImage2D(
                    GL_TEXTURE_2D,
                    0,
                    GL_RGBA,
                    static_cast<GLsizei>(hd->width),
                    static_cast<GLsizei>(hd->height),
                    0,
                    GL_RGBA,
                    GL_UNSIGNED_BYTE,
                    hd->rgba.data());
                m_textureStorage[slot] = TextureStorage{hd->width, hd->height, GR_TEXFMT_P_8};
                applyTextureMipAndAniso(hd->width, hd->height);
                return;
            }
        }
    }

    const GLsizei textureWidth = static_cast<GLsizei>(width);
    const GLsizei textureHeight = static_cast<GLsizei>(height);
    const auto found = m_textureStorage.find(slot);
    if (found != m_textureStorage.end() && found->second.format == GR_TEXFMT_P_8 &&
        found->second.width == width && found->second.height == height)
    {
        m_api->texSubImage2D(GL_TEXTURE_2D, 0, 0, 0, textureWidth, textureHeight, GL_RGBA, GL_UNSIGNED_BYTE, m_paletteBuffer.data());
    }
    else
    {
        m_api->texImage2D(GL_TEXTURE_2D, 0, GL_RGBA, textureWidth, textureHeight, 0, GL_RGBA, GL_UNSIGNED_BYTE, m_paletteBuffer.data());
        m_textureStorage[slot] = TextureStorage{width, height, GR_TEXFMT_P_8};
    }
    applyTextureMipAndAniso(width, height);
}

void GlBackend::bindTexture(std::uint32_t address)
{
    if (!m_initialized)
    {
        return;
    }

    const std::uint32_t slot = address >> 2;
    if (slot >= m_textureIds.size() || m_textureIds[slot] == 0)
    {
        bindTextureId(0);
        return;
    }

    bindTextureId(m_textureIds[slot]);
}

std::uint32_t GlBackend::createOverlayTexture(std::uint32_t width, std::uint32_t height, const std::uint8_t* rgba)
{
    if (!m_initialized || width == 0 || height == 0 || rgba == nullptr)
    {
        return 0;
    }

    const GLuint previousTexture = m_boundTexture[static_cast<std::size_t>(TEXTURE_UNIT)];

    GLuint id = 0;
    m_api->genTextures(1, &id);
    if (id == 0)
    {
        return 0;
    }
    bindTextureId(id);
    m_api->texParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    m_api->texParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    m_api->texParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    m_api->texParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    m_api->texImage2D(
        GL_TEXTURE_2D,
        0,
        GL_RGBA,
        static_cast<GLsizei>(width),
        static_cast<GLsizei>(height),
        0,
        GL_RGBA,
        GL_UNSIGNED_BYTE,
        rgba);
    bindTextureId(previousTexture);
    m_overlayTextureIds.push_back(id);
    return static_cast<std::uint32_t>(id);
}

void GlBackend::destroyOverlayTexture(std::uint32_t texture)
{
    if (!m_initialized || texture == 0)
    {
        return;
    }
    const GLuint id = static_cast<GLuint>(texture);
    for (auto it = m_overlayTextureIds.begin(); it != m_overlayTextureIds.end(); ++it)
    {
        if (*it == id)
        {
            m_api->deleteTextures(1, &id);
            for (GLuint& bound : m_boundTexture)
            {
                if (bound == id)
                {
                    bound = 0;
                }
            }
            m_overlayTextureIds.erase(it);
            return;
        }
    }
}

void GlBackend::drawOverlay(std::uint32_t texture, const OverlayVertex* vertices, std::size_t count, std::int32_t mirrorTarget)
{
    if (!m_initialized || m_framebuffer == 0 || vertices == nullptr || count == 0)
    {
        return;
    }

    renderRemasterIfNeeded();

    const bool mirrored = mirrorTarget >= 0 && mirrorTarget < MIRROR_TARGET_COUNT &&
                          m_mirrorFramebuffers[mirrorTarget] != 0 && m_mirrorColorTextures[mirrorTarget] != 0;

    const GLint viewport[4] = {m_viewport[0], m_viewport[1], m_viewport[2], m_viewport[3]};
    const GLint scissorBox[4] = {m_scissor[0], m_scissor[1], m_scissor[2], m_scissor[3]};
    const GLuint previousTexture = m_boundTexture[static_cast<std::size_t>(TEXTURE_UNIT)];
    GLuint previousMirrorTexture = 0;
    if (mirrored)
    {
        setActiveTextureUnit(MIRROR_TEXTURE_UNIT);
        previousMirrorTexture = m_boundTexture[static_cast<std::size_t>(MIRROR_TEXTURE_UNIT)];
        bindTextureId(m_mirrorColorTextures[mirrorTarget]);
        setActiveTextureUnit(TEXTURE_UNIT);
    }

    m_api->bindFramebuffer(GL_FRAMEBUFFER, mainFramebuffer());
    m_api->useProgram(m_overlayProgram);
    m_currentProgram = m_overlayProgram;
    m_gameVertexSource = nullptr;

    m_api->disable(GL_DEPTH_TEST);
    m_api->enable(GL_BLEND);
    m_api->blendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    m_api->depthMask(GL_FALSE);

    const std::int32_t targetWidth = m_targetHeight * 4 / 3;
    setViewport(0, 0, targetWidth, m_targetHeight);
    setScissor(0, 0, targetWidth, m_targetHeight);

    if (m_gamePosition >= 0)
    {
        m_api->disableVertexAttribArray(static_cast<GLuint>(m_gamePosition));
    }
    if (m_gameTexCoord >= 0)
    {
        m_api->disableVertexAttribArray(static_cast<GLuint>(m_gameTexCoord));
    }
    if (m_gameColor >= 0)
    {
        m_api->disableVertexAttribArray(static_cast<GLuint>(m_gameColor));
    }
    if (m_gameFog >= 0)
    {
        m_api->disableVertexAttribArray(static_cast<GLuint>(m_gameFog));
    }
    if (m_displayPosition >= 0)
    {
        m_api->disableVertexAttribArray(static_cast<GLuint>(m_displayPosition));
    }
    if (m_displayTexCoord >= 0)
    {
        m_api->disableVertexAttribArray(static_cast<GLuint>(m_displayTexCoord));
    }

    if (m_overlayPosition >= 0)
    {
        m_api->enableVertexAttribArray(static_cast<GLuint>(m_overlayPosition));
        m_api->vertexAttribPointer(static_cast<GLuint>(m_overlayPosition), 2, GL_FLOAT, GL_FALSE, static_cast<GLsizei>(sizeof(OverlayVertex)), &vertices[0].x);
    }
    if (m_overlayTexCoord >= 0)
    {
        m_api->enableVertexAttribArray(static_cast<GLuint>(m_overlayTexCoord));
        m_api->vertexAttribPointer(static_cast<GLuint>(m_overlayTexCoord), 2, GL_FLOAT, GL_FALSE, static_cast<GLsizei>(sizeof(OverlayVertex)), &vertices[0].u);
    }
    if (m_overlayColor >= 0)
    {
        m_api->enableVertexAttribArray(static_cast<GLuint>(m_overlayColor));
        m_api->vertexAttribPointer(static_cast<GLuint>(m_overlayColor), 4, GL_UNSIGNED_BYTE, GL_TRUE, static_cast<GLsizei>(sizeof(OverlayVertex)), &vertices[0].r);
    }

    if (texture != 0)
    {
        bindTextureId(static_cast<GLuint>(texture));
        m_api->uniform1f(m_overlayTextureEnabled, 1.0F);
    }
    else
    {
        bindTextureId(m_overlayWhiteTexture);
        m_api->uniform1f(m_overlayTextureEnabled, 0.0F);
    }
    m_api->uniform1f(m_overlayMirrorMode, mirrored ? 1.0F : 0.0F);

    m_api->drawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(count));
    bindTextureId(previousTexture);
    if (mirrored)
    {
        m_api->uniform1f(m_overlayMirrorMode, 0.0F);
        setActiveTextureUnit(MIRROR_TEXTURE_UNIT);
        bindTextureId(previousMirrorTexture);
        setActiveTextureUnit(TEXTURE_UNIT);
    }

    if (m_overlayPosition >= 0)
    {
        m_api->disableVertexAttribArray(static_cast<GLuint>(m_overlayPosition));
    }
    if (m_overlayTexCoord >= 0)
    {
        m_api->disableVertexAttribArray(static_cast<GLuint>(m_overlayTexCoord));
    }
    if (m_overlayColor >= 0)
    {
        m_api->disableVertexAttribArray(static_cast<GLuint>(m_overlayColor));
    }

    bindGameProgram();
    setViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
    setScissor(scissorBox[0], scissorBox[1], scissorBox[2], scissorBox[3]);
}

void GlBackend::setMirrorTarget(std::int32_t index)
{
    if (!m_initialized || m_framebuffer == 0)
    {
        return;
    }

    const std::int32_t target = (index >= 0 && index < MIRROR_TARGET_COUNT && m_mirrorFramebuffers[index] != 0) ? (index + 1) : 0;
    m_activeTarget = target;
    m_api->bindFramebuffer(GL_FRAMEBUFFER, activeFramebuffer());
    if (target == 0)
    {
        return;
    }

    const GLint scissorBox[4] = {m_scissor[0], m_scissor[1], m_scissor[2], m_scissor[3]};
    const std::int32_t targetWidth = m_targetHeight * 4 / 3;
    setScissor(0, 0, targetWidth, m_targetHeight);
    m_api->clearColor(0.0F, 0.0F, 0.0F, 1.0F);
    if (m_kind == platform::GlApiKind::Es)
    {
        if (m_api->clearDepthf != nullptr)
        {
            m_api->clearDepthf(1.0F);
        }
    }
    else if (m_api->clearDepth != nullptr)
    {
        m_api->clearDepth(1.0);
    }
    m_api->depthMask(GL_TRUE);
    m_api->clear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    m_api->depthMask(m_depthMask ? GL_TRUE : GL_FALSE);
    setScissor(scissorBox[0], scissorBox[1], scissorBox[2], scissorBox[3]);
    m_currentProgram = 0;
}

std::unique_ptr<IGlideBackend> createGlBackend(std::string& error)
{
    if (!nfs::app::ensureGlContext(error))
    {
        return nullptr;
    }

    return std::make_unique<GlBackend>(nfs::app::g_glContext->api(), nfs::app::g_glContext->kind());
}

}
