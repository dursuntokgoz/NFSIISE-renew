#pragma once

#include <array>
#include <cstddef>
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

/* Returns the authentic NFS II SE PC .geo car model stem (e.g. "mcf1", "ff50", "f355")
 * matching the internal game carIndex table, or empty string if out of range. */
std::string nfs2CarStemForIndex(std::int32_t carIndex);

/* Returns the authentic NFS II SE PC .trk track stem (e.g. "tr00" .. "tr07")
 * matching the internal game trackIndex table. */
std::string nfs2TrackStemForIndex(std::int32_t trackIndex);

/* Builds the local-space animated wheel matrix around the wheel pivot. */
Mat4 buildWheelLocalMatrix(const Vec3& pivot, float steeringRadians, float spinRadians, bool isFrontWheel);

/* Modern 3D PBR Render Engine:
 * - Cook-Torrance GGX + Clearcoat automotive paint + procedural IBL sky reflections
 * - 3-Cascade Directional Shadow Maps (CSM) with smooth cascade blending (adapted from OpenNFS, MIT)
 * - Dynamic procedural skydome with animated drifting clouds, sun/moon & twinkling starfield
 * - Real EA QFS/FSH albedo textures + OpenNFS NFS2 CarMaterials alpha-channel paint masking
 * - Dual-cone vehicle headlight spotlights, wet-asphalt rain reflections & animated wheels. */
class PbrRenderer
{
public:
    static constexpr std::size_t CSM_NUM_CASCADES = 3;
    static constexpr std::int32_t SHADOW_MAP_SIZE = 1024;

    PbrRenderer() = default;
    ~PbrRenderer() = default;

    PbrRenderer(const PbrRenderer&) = delete;
    PbrRenderer& operator=(const PbrRenderer&) = delete;

    bool initialize(const platform::GlApi& api, platform::GlApiKind kind, std::string& error);
    void shutdown();
    bool ready() const;

    /* Explicitly uploads and registers a CPU MeshAsset under the given cache key
     * (e.g. "car_0" or "track_0"), replacing any previously cached GPU asset. */
    bool registerMeshAsset(const std::string& key, const MeshAsset& cpuAsset);

    /* Renders the 3-cascade CSM shadow pass and the 3D PBR scene into
     * targetFramebuffer at the given dimensions. */
    void renderScene(const SceneFrame& frame, GLuint targetFramebuffer, std::int32_t targetWidth, std::int32_t targetHeight);

private:
    struct GpuSubMesh
    {
        GLuint vbo = 0;
        GLuint ibo = 0;
        GLuint albedoTexture = 0;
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
    bool createShadowMaps();
    void destroyShadowMaps();
    void destroyGpuMesh(GpuMeshAsset& mesh);
    void destroyMeshes();

    GLuint uploadAlbedoTexture(const RgbaTextureData& texture, MaterialTag tag);
    const GpuMeshAsset* getOrUploadAsset(const std::string& key, const MeshAsset& cpuAsset);
    void drawMesh(const GpuMeshAsset& mesh, const Mat4& modelMatrix, const Mat4& shadowLightSpace, bool shadowPass, const CarDrawParams& params);
    void renderSky(
        const EnvironmentState& env,
        const Vec3& camRight,
        const Vec3& camUp,
        const Vec3& camForward,
        float aspect,
        float fovRad,
        float timeSeconds);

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
    std::array<GLint, CSM_NUM_CASCADES> m_pbrUniLightSpace{-1, -1, -1};
    GLint m_pbrUniCascadeSplits = -1;
    GLint m_pbrUniCameraPos = -1;
    GLint m_pbrUniSunDir = -1;
    GLint m_pbrUniSunColor = -1;
    GLint m_pbrUniSkyTop = -1;
    GLint m_pbrUniSkyHorizon = -1;
    GLint m_pbrUniBaseColor = -1;
    GLint m_pbrUniSecondaryColor = -1;
    GLint m_pbrUniMaterialParams = -1; /* metallic, roughness, clearcoat, clearcoatRoughness */
    GLint m_pbrUniMaterialTag = -1;
    GLint m_pbrUniEmissive = -1;
    GLint m_pbrUniFogColor = -1;
    GLint m_pbrUniFogParams = -1;      /* enabled, density, rainWetness, nightFactor */
    GLint m_pbrUniHeadlightPosL = -1;
    GLint m_pbrUniHeadlightPosR = -1;
    GLint m_pbrUniHeadlightDir = -1;
    GLint m_pbrUniHeadlightIntensity = -1;
    GLint m_pbrUniAlbedoMap = -1;
    GLint m_pbrUniTextureParams = -1;  /* hasAlbedo, usesNfs2PaintMask, 0, 0 */
    std::array<GLint, CSM_NUM_CASCADES> m_pbrUniShadowMaps{-1, -1, -1};
    GLint m_pbrUniHasShadowMap = -1;

    /* 3-Cascade Directional Shadow Map program & FBOs */
    GLuint m_shadowVs = 0;
    GLuint m_shadowFs = 0;
    GLuint m_shadowProgram = 0;
    GLint m_shadowAttrPos = -1;
    GLint m_shadowUniLightMvp = -1;
    std::array<GLuint, CSM_NUM_CASCADES> m_shadowFbo{0, 0, 0};
    std::array<GLuint, CSM_NUM_CASCADES> m_shadowDepthTex{0, 0, 0};
    std::array<GLuint, CSM_NUM_CASCADES> m_shadowDepthRbo{0, 0, 0};
    bool m_hasShadows = false;

    /* Dynamic procedural skydome program */
    GLuint m_skyVs = 0;
    GLuint m_skyFs = 0;
    GLuint m_skyProgram = 0;
    GLint m_skyAttrPos = -1;
    GLint m_skyUniTop = -1;
    GLint m_skyUniHorizon = -1;
    GLint m_skyUniSunDir = -1;
    GLint m_skyUniCamRight = -1;
    GLint m_skyUniCamUp = -1;
    GLint m_skyUniCamForward = -1;
    GLint m_skyUniSkyParams = -1;      /* aspect, tanHalfFov, timeSeconds, weatherCloudFactor */
    GLint m_skyUniNightFactor = -1;

    std::unordered_map<std::string, GpuMeshAsset> m_gpuMeshes;
};

}
