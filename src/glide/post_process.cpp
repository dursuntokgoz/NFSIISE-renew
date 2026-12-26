#include "glide/post_process.hpp"

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

namespace nfs::glide {

namespace {

const char* shaderPreamble(platform::GlApiKind kind)
{
    return kind == platform::GlApiKind::Es ? "precision mediump float;\n" : "#version 110\n";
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
attribute vec2 aPosition;
attribute vec2 aTexCoord;

varying vec2 vTexCoord;

void main()
{
    vTexCoord = aTexCoord;
    gl_Position = vec4(aPosition, 0.0, 1.0);
}
)";

const char* BRIGHT_FRAGMENT_BODY = R"(
varying vec2 vTexCoord;

uniform sampler2D uSource;

void main()
{
    vec3 color = texture2D(uSource, vTexCoord).rgb;
    float luma = dot(color, vec3(0.2126, 0.7152, 0.0722));
    float threshold = 0.72;
    float knee = 0.25;
    float soft = clamp(luma - threshold + knee, 0.0, 2.0 * knee);
    soft = (soft * soft) / (4.0 * knee + 0.0001);
    float contrib = max(soft, luma - threshold) / max(luma, 0.0001);
    gl_FragColor = vec4(color * max(contrib, 0.0), 1.0);
}
)";

const char* BLUR_FRAGMENT_BODY = R"(
varying vec2 vTexCoord;

uniform sampler2D uSource;
uniform vec2 uDirection;

void main()
{
    vec3 sum = texture2D(uSource, vTexCoord).rgb * 0.227027;
    sum += texture2D(uSource, vTexCoord + uDirection * 1.384615).rgb * 0.316216;
    sum += texture2D(uSource, vTexCoord - uDirection * 1.384615).rgb * 0.316216;
    sum += texture2D(uSource, vTexCoord + uDirection * 3.230769).rgb * 0.070270;
    sum += texture2D(uSource, vTexCoord - uDirection * 3.230769).rgb * 0.070270;
    gl_FragColor = vec4(sum, 1.0);
}
)";

const char* COMPOSITE_FRAGMENT_BODY = R"(
varying vec2 vTexCoord;

uniform sampler2D uSource;
uniform sampler2D uBloom;
uniform vec2 uTexelSize;
uniform float uFxaaEnabled;
uniform float uBloomEnabled;
uniform float uBloomIntensity;
uniform float uSharpenStrength;
uniform float uMotionBlurStrength;
uniform float uToneMappingMode;
uniform float uGamma;

float rgbLuma(vec3 rgb)
{
    return dot(rgb, vec3(0.299, 0.587, 0.114));
}

vec3 sampleFxaa(vec2 uv)
{
    vec3 rgbNW = texture2D(uSource, uv + vec2(-1.0, -1.0) * uTexelSize).rgb;
    vec3 rgbNE = texture2D(uSource, uv + vec2( 1.0, -1.0) * uTexelSize).rgb;
    vec3 rgbSW = texture2D(uSource, uv + vec2(-1.0,  1.0) * uTexelSize).rgb;
    vec3 rgbSE = texture2D(uSource, uv + vec2( 1.0,  1.0) * uTexelSize).rgb;
    vec3 rgbM  = texture2D(uSource, uv).rgb;

    float lumaNW = rgbLuma(rgbNW);
    float lumaNE = rgbLuma(rgbNE);
    float lumaSW = rgbLuma(rgbSW);
    float lumaSE = rgbLuma(rgbSE);
    float lumaM  = rgbLuma(rgbM);

    float lumaMin = min(lumaM, min(min(lumaNW, lumaNE), min(lumaSW, lumaSE)));
    float lumaMax = max(lumaM, max(max(lumaNW, lumaNE), max(lumaSW, lumaSE)));
    float lumaRange = lumaMax - lumaMin;

    if (lumaRange < max(0.0312, lumaMax * 0.125))
    {
        return rgbM;
    }

    vec2 dir;
    dir.x = -((lumaNW + lumaNE) - (lumaSW + lumaSE));
    dir.y =  ((lumaNW + lumaSW) - (lumaNE + lumaSE));

    float dirReduce = max((lumaNW + lumaNE + lumaSW + lumaSE) * 0.03125, 0.0078125);
    float rcpDirMin = 1.0 / (min(abs(dir.x), abs(dir.y)) + dirReduce);
    dir = clamp(dir * rcpDirMin, vec2(-8.0, -8.0), vec2(8.0, 8.0)) * uTexelSize;

    vec3 rgbA = 0.5 * (
        texture2D(uSource, uv + dir * (1.0 / 3.0 - 0.5)).rgb +
        texture2D(uSource, uv + dir * (2.0 / 3.0 - 0.5)).rgb);
    vec3 rgbB = rgbA * 0.5 + 0.25 * (
        texture2D(uSource, uv + dir * -0.5).rgb +
        texture2D(uSource, uv + dir *  0.5).rgb);

    float lumaB = rgbLuma(rgbB);
    if (lumaB < lumaMin || lumaB > lumaMax)
    {
        return rgbA;
    }
    return rgbB;
}

vec3 applyCasSharpen(vec3 center, vec2 uv, float strength)
{
    vec3 n = texture2D(uSource, uv + vec2(0.0, -uTexelSize.y)).rgb;
    vec3 s = texture2D(uSource, uv + vec2(0.0,  uTexelSize.y)).rgb;
    vec3 e = texture2D(uSource, uv + vec2( uTexelSize.x, 0.0)).rgb;
    vec3 w = texture2D(uSource, uv + vec2(-uTexelSize.x, 0.0)).rgb;

    vec3 minC = min(center, min(min(n, s), min(e, w)));
    vec3 maxC = max(center, max(max(n, s), max(e, w)));
    vec3 blur = (n + s + e + w) * 0.25;
    vec3 sharpened = center + (center - blur) * (strength * 0.85);
    /* Clamp to local neighborhood bounds to prevent haloing. */
    return clamp(sharpened, minC * 0.95, maxC * 1.05);
}

vec3 applyRadialSpeedBlur(vec3 baseColor, vec2 uv, float strength)
{
    vec2 fromCenter = uv - vec2(0.5, 0.52);
    float dist = length(fromCenter);
    /* Keep center road sharp; ramp blur quadratically toward screen edges. */
    float edgeMask = smoothstep(0.18, 0.72, dist);
    float amount = strength * edgeMask * 0.032;
    if (amount <= 0.0002)
    {
        return baseColor;
    }

    vec2 stepVec = fromCenter * amount;
    vec3 accum = baseColor * 0.30;
    accum += texture2D(uSource, clamp(uv - stepVec * 0.4, 0.0, 1.0)).rgb * 0.24;
    accum += texture2D(uSource, clamp(uv - stepVec * 0.8, 0.0, 1.0)).rgb * 0.19;
    accum += texture2D(uSource, clamp(uv - stepVec * 1.2, 0.0, 1.0)).rgb * 0.15;
    accum += texture2D(uSource, clamp(uv - stepVec * 1.6, 0.0, 1.0)).rgb * 0.12;
    return accum;
}

vec3 toneMapAces(vec3 x)
{
    /* Narkowicz ACES filmic approximation, scaled to preserve classic brightness. */
    vec3 v = x * 1.12;
    return clamp((v * (2.51 * v + 0.03)) / (v * (2.43 * v + 0.59) + 0.14), 0.0, 1.0);
}

vec3 toneMapReinhard(vec3 x)
{
    return x / (vec3(1.0) + x);
}

void main()
{
    vec3 color = uFxaaEnabled > 0.5 ? sampleFxaa(vTexCoord) : texture2D(uSource, vTexCoord).rgb;

    if (uSharpenStrength > 0.001)
    {
        color = applyCasSharpen(color, vTexCoord, uSharpenStrength);
    }

    if (uMotionBlurStrength > 0.001)
    {
        color = applyRadialSpeedBlur(color, vTexCoord, uMotionBlurStrength);
    }

    if (uBloomEnabled > 0.5)
    {
        vec3 bloom = texture2D(uBloom, vTexCoord).rgb;
        color += bloom * uBloomIntensity;
    }

    if (uToneMappingMode > 1.5)
    {
        color = toneMapReinhard(color);
    }
    else if (uToneMappingMode > 0.5)
    {
        color = toneMapAces(color);
    }
    else
    {
        color = clamp(color, 0.0, 1.0);
    }

    color = pow(max(color, vec3(0.0)), vec3(1.0 / max(uGamma, 0.01)));
    gl_FragColor = vec4(color, 1.0);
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

    if (m_api->uniform2f == nullptr)
    {
        error = "post-process requires glUniform2f";
        return false;
    }

    const std::string preamble = shaderPreamble(kind);
    if (!compileShader(GL_VERTEX_SHADER, preamble + QUAD_VERTEX_BODY, m_quadVertexShader, error) ||
        !compileShader(GL_FRAGMENT_SHADER, preamble + BRIGHT_FRAGMENT_BODY, m_brightFragmentShader, error) ||
        !compileShader(GL_FRAGMENT_SHADER, preamble + BLUR_FRAGMENT_BODY, m_blurFragmentShader, error) ||
        !compileShader(GL_FRAGMENT_SHADER, preamble + COMPOSITE_FRAGMENT_BODY, m_compositeFragmentShader, error))
    {
        shutdown();
        return false;
    }

    if (!linkProgram(m_quadVertexShader, m_brightFragmentShader, m_brightProgram, "bright", error) ||
        !linkProgram(m_quadVertexShader, m_blurFragmentShader, m_blurProgram, "blur", error) ||
        !linkProgram(m_quadVertexShader, m_compositeFragmentShader, m_compositeProgram, "composite", error))
    {
        shutdown();
        return false;
    }

    m_brightPos = m_api->getAttribLocation(m_brightProgram, "aPosition");
    m_brightUv = m_api->getAttribLocation(m_brightProgram, "aTexCoord");
    m_brightSource = m_api->getUniformLocation(m_brightProgram, "uSource");

    m_blurPos = m_api->getAttribLocation(m_blurProgram, "aPosition");
    m_blurUv = m_api->getAttribLocation(m_blurProgram, "aTexCoord");
    m_blurSource = m_api->getUniformLocation(m_blurProgram, "uSource");
    m_blurDirection = m_api->getUniformLocation(m_blurProgram, "uDirection");

    m_compositePos = m_api->getAttribLocation(m_compositeProgram, "aPosition");
    m_compositeUv = m_api->getAttribLocation(m_compositeProgram, "aTexCoord");
    m_compositeSource = m_api->getUniformLocation(m_compositeProgram, "uSource");
    m_compositeBloom = m_api->getUniformLocation(m_compositeProgram, "uBloom");
    m_compositeTexelSize = m_api->getUniformLocation(m_compositeProgram, "uTexelSize");
    m_compositeFxaa = m_api->getUniformLocation(m_compositeProgram, "uFxaaEnabled");
    m_compositeBloomEnabled = m_api->getUniformLocation(m_compositeProgram, "uBloomEnabled");
    m_compositeBloomIntensity = m_api->getUniformLocation(m_compositeProgram, "uBloomIntensity");
    m_compositeSharpenStrength = m_api->getUniformLocation(m_compositeProgram, "uSharpenStrength");
    m_compositeMotionBlurStrength = m_api->getUniformLocation(m_compositeProgram, "uMotionBlurStrength");
    m_compositeToneMode = m_api->getUniformLocation(m_compositeProgram, "uToneMappingMode");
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

    for (int index = 0; index < 2; ++index)
    {
        if (m_bloomTex[index] != 0)
        {
            m_api->deleteTextures(1, &m_bloomTex[index]);
            m_bloomTex[index] = 0;
        }
        if (m_bloomFbo[index] != 0)
        {
            m_api->deleteFramebuffers(1, &m_bloomFbo[index]);
            m_bloomFbo[index] = 0;
        }
    }
    m_bloomWidth = 0;
    m_bloomHeight = 0;
}

void PostProcessPipeline::shutdown()
{
    if (m_api != nullptr)
    {
        destroyTargets();
        if (m_compositeProgram != 0)
        {
            m_api->deleteProgram(m_compositeProgram);
            m_compositeProgram = 0;
        }
        if (m_blurProgram != 0)
        {
            m_api->deleteProgram(m_blurProgram);
            m_blurProgram = 0;
        }
        if (m_brightProgram != 0)
        {
            m_api->deleteProgram(m_brightProgram);
            m_brightProgram = 0;
        }
        if (m_compositeFragmentShader != 0)
        {
            m_api->deleteShader(m_compositeFragmentShader);
            m_compositeFragmentShader = 0;
        }
        if (m_blurFragmentShader != 0)
        {
            m_api->deleteShader(m_blurFragmentShader);
            m_blurFragmentShader = 0;
        }
        if (m_brightFragmentShader != 0)
        {
            m_api->deleteShader(m_brightFragmentShader);
            m_brightFragmentShader = 0;
        }
        if (m_quadVertexShader != 0)
        {
            m_api->deleteShader(m_quadVertexShader);
            m_quadVertexShader = 0;
        }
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

    const std::int32_t halfW = std::max<std::int32_t>(1, width / 2);
    const std::int32_t halfH = std::max<std::int32_t>(1, height / 2);
    if (halfW == m_bloomWidth && halfH == m_bloomHeight && m_bloomFbo[0] != 0)
    {
        return true;
    }

    destroyTargets();

    for (int index = 0; index < 2; ++index)
    {
        m_api->genFramebuffers(1, &m_bloomFbo[index]);
        m_api->bindFramebuffer(GL_FRAMEBUFFER, m_bloomFbo[index]);

        m_api->genTextures(1, &m_bloomTex[index]);
        m_api->activeTexture(GL_TEXTURE0);
        m_api->bindTexture(GL_TEXTURE_2D, m_bloomTex[index]);
        m_api->texImage2D(GL_TEXTURE_2D, 0, GL_RGBA, halfW, halfH, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        m_api->texParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        m_api->texParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        m_api->texParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        m_api->texParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        m_api->framebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_bloomTex[index], 0);

        if (m_api->checkFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        {
            std::fprintf(stderr, "post_process: incomplete bloom FBO at %dx%d\n", halfW, halfH);
            destroyTargets();
            m_api->bindFramebuffer(GL_FRAMEBUFFER, 0);
            return false;
        }
    }

    m_api->bindTexture(GL_TEXTURE_2D, 0);
    m_api->bindFramebuffer(GL_FRAMEBUFFER, 0);
    m_bloomWidth = halfW;
    m_bloomHeight = halfH;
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

    bool bloomReady = false;
    if (settings.bloom && settings.bloomIntensity > 0.001F && resize(sourceWidth, sourceHeight))
    {
        bloomReady = true;

        /* Pass 1: bright-pass extract into bloomFbo[0]. */
        m_api->bindFramebuffer(GL_FRAMEBUFFER, m_bloomFbo[0]);
        m_api->viewport(0, 0, m_bloomWidth, m_bloomHeight);
        m_api->scissor(0, 0, m_bloomWidth, m_bloomHeight);
        m_api->useProgram(m_brightProgram);
        m_api->activeTexture(GL_TEXTURE0);
        m_api->bindTexture(GL_TEXTURE_2D, sourceTexture);
        m_api->uniform1i(m_brightSource, 0);
        drawFullscreenQuad(m_brightPos, m_brightUv);

        /* Pass 2: horizontal Gaussian blur into bloomFbo[1]. */
        m_api->bindFramebuffer(GL_FRAMEBUFFER, m_bloomFbo[1]);
        m_api->useProgram(m_blurProgram);
        m_api->bindTexture(GL_TEXTURE_2D, m_bloomTex[0]);
        m_api->uniform1i(m_blurSource, 0);
        m_api->uniform2f(m_blurDirection, 1.0F / static_cast<float>(m_bloomWidth), 0.0F);
        drawFullscreenQuad(m_blurPos, m_blurUv);

        /* Pass 3: vertical Gaussian blur back into bloomFbo[0]. */
        m_api->bindFramebuffer(GL_FRAMEBUFFER, m_bloomFbo[0]);
        m_api->bindTexture(GL_TEXTURE_2D, m_bloomTex[1]);
        m_api->uniform2f(m_blurDirection, 0.0F, 1.0F / static_cast<float>(m_bloomHeight));
        drawFullscreenQuad(m_blurPos, m_blurUv);
    }

    /* Pass 4: final composite (FXAA + Bloom + Tone Mapping + Gamma) to screen. */
    m_api->bindFramebuffer(GL_FRAMEBUFFER, 0);
    m_api->viewport(viewportX, viewportY, viewportWidth, viewportHeight);
    m_api->scissor(viewportX, viewportY, viewportWidth, viewportHeight);

    m_api->useProgram(m_compositeProgram);
    m_api->activeTexture(GL_TEXTURE0);
    m_api->bindTexture(GL_TEXTURE_2D, sourceTexture);
    m_api->uniform1i(m_compositeSource, 0);

    m_api->activeTexture(GL_TEXTURE1);
    m_api->bindTexture(GL_TEXTURE_2D, bloomReady ? m_bloomTex[0] : sourceTexture);
    m_api->uniform1i(m_compositeBloom, 1);

    m_api->uniform2f(
        m_compositeTexelSize,
        1.0F / static_cast<float>(sourceWidth),
        1.0F / static_cast<float>(sourceHeight));
    m_api->uniform1f(m_compositeFxaa, settings.fxaa ? 1.0F : 0.0F);
    m_api->uniform1f(m_compositeBloomEnabled, bloomReady ? 1.0F : 0.0F);
    m_api->uniform1f(m_compositeBloomIntensity, settings.bloomIntensity);
    m_api->uniform1f(m_compositeSharpenStrength, settings.sharpen ? settings.sharpenIntensity : 0.0F);
    const float motionStrength = settings.motionBlur ? (settings.motionBlurIntensity * std::clamp(settings.speedFactor, 0.0F, 1.0F)) : 0.0F;
    m_api->uniform1f(m_compositeMotionBlurStrength, motionStrength);
    m_api->uniform1f(m_compositeToneMode, static_cast<float>(settings.toneMappingMode));
    m_api->uniform1f(m_compositeGamma, settings.gamma);

    drawFullscreenQuad(m_compositePos, m_compositeUv);

    m_api->bindTexture(GL_TEXTURE_2D, 0);
    m_api->activeTexture(GL_TEXTURE0);
    m_api->bindTexture(GL_TEXTURE_2D, 0);
}

}
