#pragma once

#include <cstdint>
#include <string>

#include "platform/gl_api.hpp"
#include "platform/gl_context.hpp"

namespace nfs::glide {

struct PostProcessSettings
{
    bool enabled = true;
    bool inRace = false;
    bool rainEnabled = false;
    bool nightMode = false;
    bool ssao = true;
    float ssaoIntensity = 0.55F;
    bool ssr = true;
    float ssrIntensity = 0.35F;
    bool fxaa = true;
    bool bloom = true;
    float bloomIntensity = 0.22F;
    bool sharpen = true;
    float sharpenIntensity = 0.22F;
    bool motionBlur = true;
    float motionBlurIntensity = 0.28F;
    float speedFactor = 0.0F;         /* 0.0 .. 1.0 normalized player speed */
    float exposure = 0.95F;           /* 0.5 .. 1.8 calibrated linear filmic exposure */
    std::int32_t toneMappingMode = 1; /* 0 = none, 1 = ACES, 2 = Reinhard */
    float gamma = 1.0F;               /* Glide grGammaCorrectionValue */
};

/* Next-Gen Multi-Pass Post-Processing Pipeline:
 *   1) Half-res Depth-Buffer SSAO + Edge-Aware Blur (contact shadows under cars/walls)
 *   2) 3-Level Progressive Linear HDR Bloom Pyramid (selective bright lights only)
 *   3) Depth-Aware Screen-Space Road Reflections (SSR)
 *   4) FXAA + Speed-Reactive Radial Motion Blur + Calibrated Linear ACES Filmic
 *      Tone Mapping + sRGB Encode + CAS Sharpening
 * Automatically selects GLSL 330 / GLES 300 es on GL 3.x+ and degrades cleanly
 * to GLSL 110 / GLES 2.0 on legacy hardware. */
class PostProcessPipeline
{
public:
    PostProcessPipeline() = default;
    ~PostProcessPipeline() = default;

    PostProcessPipeline(const PostProcessPipeline&) = delete;
    PostProcessPipeline& operator=(const PostProcessPipeline&) = delete;

    bool initialize(const platform::GlApi& api, platform::GlApiKind kind, std::string& error);
    void shutdown();

    bool resize(std::int32_t width, std::int32_t height);
    bool ready() const;

    /* Executes SSAO, progressive HDR bloom, SSR, and final filmic composite
     * into the default framebuffer (FBO 0) at the given viewport rectangle.
     * depthTexture may be 0 on legacy GPUs without readable depth textures. */
    void execute(
        GLuint sourceTexture,
        GLuint depthTexture,
        std::int32_t sourceWidth,
        std::int32_t sourceHeight,
        std::int32_t viewportX,
        std::int32_t viewportY,
        std::int32_t viewportWidth,
        std::int32_t viewportHeight,
        const PostProcessSettings& settings);

private:
    bool compileShader(GLenum type, const std::string& source, GLuint& shader, std::string& error);
    bool linkProgram(GLuint vertexShader, GLuint fragmentShader, GLuint& program, const char* name, std::string& error);
    void destroyTargets();
    void drawFullscreenQuad(GLint posLoc, GLint uvLoc);

    static constexpr int BLOOM_MIP_COUNT = 3;

    const platform::GlApi* m_api = nullptr;
    platform::GlApiKind m_kind = platform::GlApiKind::Desktop;
    bool m_modernGl = false;
    bool m_initialized = false;

    GLuint m_quadVertexShader = 0;

    /* Linear HDR bright-pass extract */
    GLuint m_brightFragmentShader = 0;
    GLuint m_brightProgram = 0;
    GLint m_brightPos = -1;
    GLint m_brightUv = -1;
    GLint m_brightSource = -1;
    GLint m_brightTexelSize = -1;
    GLint m_brightGamma = -1;

    /* Progressive Kawase/Gaussian blur */
    GLuint m_blurFragmentShader = 0;
    GLuint m_blurProgram = 0;
    GLint m_blurPos = -1;
    GLint m_blurUv = -1;
    GLint m_blurSource = -1;
    GLint m_blurDirection = -1;

    /* Half-res Depth-Buffer SSAO */
    GLuint m_ssaoFragmentShader = 0;
    GLuint m_ssaoProgram = 0;
    GLint m_ssaoPos = -1;
    GLint m_ssaoUv = -1;
    GLint m_ssaoDepth = -1;
    GLint m_ssaoTexelSize = -1;
    GLint m_ssaoAspect = -1;

    /* Edge-preserving SSAO blur */
    GLuint m_ssaoBlurFragmentShader = 0;
    GLuint m_ssaoBlurProgram = 0;
    GLint m_ssaoBlurPos = -1;
    GLint m_ssaoBlurUv = -1;
    GLint m_ssaoBlurAo = -1;
    GLint m_ssaoBlurDepth = -1;
    GLint m_ssaoBlurDirection = -1;

    /* Final Filmic Composite (SSAO + SSR + 3-mip Bloom + Motion Blur + ACES + CAS) */
    GLuint m_compositeFragmentShader = 0;
    GLuint m_compositeProgram = 0;
    GLint m_compositePos = -1;
    GLint m_compositeUv = -1;
    GLint m_compositeSource = -1;
    GLint m_compositeDepth = -1;
    GLint m_compositeAo = -1;
    GLint m_compositeBloom0 = -1;
    GLint m_compositeBloom1 = -1;
    GLint m_compositeBloom2 = -1;
    GLint m_compositeTexelSize = -1;
    GLint m_compositeFlags0 = -1;  /* x=fxaa, y=inRace, z=hasDepth, w=hasAo */
    GLint m_compositeFlags1 = -1;  /* x=bloomIntensity, y=ssaoIntensity, z=ssrIntensity, w=rainFactor */
    GLint m_compositeParams = -1;  /* x=sharpenStrength, y=motionBlurStrength, z=exposure, w=toneMode */
    GLint m_compositeGamma = -1;

    /* 3-level bloom mip chain (ping-pong per mip via scratch buffer) */
    GLuint m_bloomFbo[BLOOM_MIP_COUNT] = {};
    GLuint m_bloomTex[BLOOM_MIP_COUNT] = {};
    GLuint m_bloomScratchFbo[BLOOM_MIP_COUNT] = {};
    GLuint m_bloomScratchTex[BLOOM_MIP_COUNT] = {};
    std::int32_t m_bloomWidths[BLOOM_MIP_COUNT] = {};
    std::int32_t m_bloomHeights[BLOOM_MIP_COUNT] = {};

    /* Half-res SSAO ping-pong targets */
    GLuint m_aoFbo[2] = {};
    GLuint m_aoTex[2] = {};
    std::int32_t m_targetSourceWidth = 0;
    std::int32_t m_targetSourceHeight = 0;
};

}
