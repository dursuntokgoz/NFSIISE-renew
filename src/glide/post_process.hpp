#pragma once

#include <cstdint>
#include <string>

#include "platform/gl_api.hpp"
#include "platform/gl_context.hpp"

namespace nfs::glide {

struct PostProcessSettings
{
    bool enabled = true;
    bool fxaa = true;
    bool bloom = true;
    float bloomIntensity = 0.30F;
    bool sharpen = true;
    float sharpenIntensity = 0.30F;
    bool motionBlur = true;
    float motionBlurIntensity = 0.35F;
    float speedFactor = 0.0F; /* 0.0 .. 1.0 normalized player speed for radial blur */
    std::int32_t toneMappingMode = 1; /* 0 = none, 1 = ACES, 2 = Reinhard */
    float gamma = 1.0F;
};

/* Multi-pass post-processing pipeline (Bloom bright-pass -> separable Gaussian
 * blur -> FXAA + Radial Speed Motion Blur + CAS Sharpen + Tone Mapping + Gamma).
 * Compatible with both Desktop GL 2.0/3.3 and GLES 2.0/3.0. */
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

    /* Runs bloom passes (when enabled) and renders the final composited image
     * into the currently bound framebuffer (usually default FBO 0) at the given
     * viewport rectangle. Restores active texture unit to 0 on exit. */
    void execute(
        GLuint sourceTexture,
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

    const platform::GlApi* m_api = nullptr;
    platform::GlApiKind m_kind = platform::GlApiKind::Desktop;
    bool m_initialized = false;

    GLuint m_quadVertexShader = 0;

    GLuint m_brightFragmentShader = 0;
    GLuint m_brightProgram = 0;
    GLint m_brightPos = -1;
    GLint m_brightUv = -1;
    GLint m_brightSource = -1;

    GLuint m_blurFragmentShader = 0;
    GLuint m_blurProgram = 0;
    GLint m_blurPos = -1;
    GLint m_blurUv = -1;
    GLint m_blurSource = -1;
    GLint m_blurDirection = -1;

    GLuint m_compositeFragmentShader = 0;
    GLuint m_compositeProgram = 0;
    GLint m_compositePos = -1;
    GLint m_compositeUv = -1;
    GLint m_compositeSource = -1;
    GLint m_compositeBloom = -1;
    GLint m_compositeTexelSize = -1;
    GLint m_compositeFxaa = -1;
    GLint m_compositeBloomEnabled = -1;
    GLint m_compositeBloomIntensity = -1;
    GLint m_compositeSharpenStrength = -1;
    GLint m_compositeMotionBlurStrength = -1;
    GLint m_compositeToneMode = -1;
    GLint m_compositeGamma = -1;

    GLuint m_bloomFbo[2] = {};
    GLuint m_bloomTex[2] = {};
    std::int32_t m_bloomWidth = 0;
    std::int32_t m_bloomHeight = 0;
};

}
