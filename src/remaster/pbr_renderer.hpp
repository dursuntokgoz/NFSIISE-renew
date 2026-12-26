#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "platform/gl_api.hpp"
#include "platform/gl_context.hpp"
#include "remaster/scene_types.hpp"

namespace nfs::remaster {

/* Returns an authentic metallic car paint RGB color for an NFS II SE colorIndex. */
Vec4 carPaintColorForIndex(std::int32_t colorIndex);

/* Builds the local-space animated wheel matrix around the wheel pivot. */
Mat4 buildWheelLocalMatrix(const Vec3& pivot, float steeringRadians, float spinRadians, bool isFrontWheel);

/* Modern 3D PBR Render Engine (Cook-Torrance GGX + Clearcoat car paint +
 * procedural IBL sky reflections + real-time directional PCF Shadow Mapping +
 * dynamic headlights/taillights + wet-asphalt rain reflections + animated wheels). */
class PbrRenderer
{
public:
    PbrRenderer() = default;
    ~PbrRenderer() = default;

    PbrRenderer(const PbrRenderer&) = delete;
    PbrRenderer& operator=(const PbrRenderer&) = delete;

    bool initialize(const platform::GlApi& api, platform::GlApiKind kind, std::string& error);
    void shutdown();
    bool ready() const;

    /* Renders the shadow pass (into m_shadowFbo) and the 3D PBR scene into
     * targetFramebuffer at the given dimensions. */
    void renderScene(const SceneFrame& frame, GLuint targetFramebuffer, std::int32_t targetWidth, std::int32_t targetHeight);

private:
    struct GpuSubMesh
    {
        GLuint vbo = 0;
        GLuint ibo = 0;
        std::uint32_t indexCount = 0;
        PbrMaterial material;
        bool isWheel = false;
        bool isFrontWheel = false;
        Vec3 pivot{0.0F, 0.0F, 0.0F};
    };

    struct GpuMeshAsset
    {
        std::vector<GpuSubMesh> subMeshes;
    };

    struct CarDrawParams
    {
        std::int32_t colorIndex = -1;
        float steeringRadians = 0.0F;
        float wheelSpinRadians = 0.0F;
        bool braking = false;
        bool headlightsOn = false;
    };

    bool compileShader(GLenum type, const std::string& source, GLuint& shader, std::string& error);
    bool linkProgram(GLuint vertexShader, GLuint fragmentShader, GLuint& program, const char* name, std::string& error);
    bool createShadowMap();
    void destroyShadowMap();
    void destroyMeshes();

    const GpuMeshAsset* getOrUploadAsset(const std::string& key, const MeshAsset& cpuAsset);
    void drawMesh(const GpuMeshAsset& mesh, const Mat4& modelMatrix, const Mat4& lightSpace, bool shadowPass, const CarDrawParams& params);
    void renderSky(const EnvironmentState& env);

    const platform::GlApi* m_api = nullptr;
    platform::GlApiKind m_kind = platform::GlApiKind::Desktop;
    bool m_initialized = false;

    /* Main PBR shader program */
    GLuint m_pbrVs = 0;
    GLuint m_pbrFs = 0;
    GLuint m_pbrProgram = 0;
    GLint m_pbrAttrPos = -1;
    GLint m_pbrAttrNormal = -1;
    GLint m_pbrAttrUv = -1;
    GLint m_pbrAttrColor = -1;
    GLint m_pbrUniModel = -1;
    GLint m_pbrUniViewProj = -1;
    GLint m_pbrUniLightSpace = -1;
    GLint m_pbrUniCameraPos = -1;
    GLint m_pbrUniSunDir = -1;
    GLint m_pbrUniSunColor = -1;
    GLint m_pbrUniSkyTop = -1;
    GLint m_pbrUniSkyHorizon = -1;
    GLint m_pbrUniBaseColor = -1;
    GLint m_pbrUniMaterialParams = -1; /* metallic, roughness, clearcoat, clearcoatRoughness */
    GLint m_pbrUniMaterialTag = -1;
    GLint m_pbrUniEmissive = -1;
    GLint m_pbrUniFogColor = -1;
    GLint m_pbrUniFogParams = -1;      /* enabled, density, rainWetness, nightFactor */
    GLint m_pbrUniHeadlightPos = -1;
    GLint m_pbrUniHeadlightDir = -1;
    GLint m_pbrUniHeadlightIntensity = -1;
    GLint m_pbrUniShadowMap = -1;
    GLint m_pbrUniHasShadowMap = -1;

    /* Directional Shadow Map program & FBO */
    GLuint m_shadowVs = 0;
    GLuint m_shadowFs = 0;
    GLuint m_shadowProgram = 0;
    GLint m_shadowAttrPos = -1;
    GLint m_shadowUniLightMvp = -1;
    GLuint m_shadowFbo = 0;
    GLuint m_shadowDepthTex = 0;
    GLuint m_shadowDepthRbo = 0;
    static constexpr std::int32_t SHADOW_MAP_SIZE = 1024;

    /* Sky dome gradient program */
    GLuint m_skyVs = 0;
    GLuint m_skyFs = 0;
    GLuint m_skyProgram = 0;
    GLint m_skyAttrPos = -1;
    GLint m_skyUniTop = -1;
    GLint m_skyUniHorizon = -1;
    GLint m_skyUniSunDir = -1;

    std::unordered_map<std::string, GpuMeshAsset> m_gpuMeshes;
};

}
